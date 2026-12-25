// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-room Specctra session (.ses) reader. See include/kr/ses_reader.hpp.
#include "kr/ses_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "kr/current_sizing.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/power_planes.hpp"
#include "kr/sexpr.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr {

namespace {

constexpr double kDedupTolUm = 0.25;
constexpr double kDedupCellUm = 1.0;  // strictly > 2 * kDedupTolUm so 3x3 neighbor probe is exact

bool valid_coord_um(double v) { return std::isfinite(v) && std::abs(v) <= kMaxLengthUm; }

bool same_pt(Vec2 a, Vec2 b) { return std::abs(a.x - b.x) <= kDedupTolUm && std::abs(a.y - b.y) <= kDedupTolUm; }

int64_t qcell(double v) { return static_cast<int64_t>(std::floor(v / kDedupCellUm)); }

uint64_t hash_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

bool wires_equal(const FixedWire& a, const FixedWire& b) {
    if (a.net != b.net || a.layer != b.layer || a.pts.size() != b.pts.size()) return false;
    if (std::abs(a.width - b.width) > kDedupTolUm) return false;
    bool fwd = true;
    for (std::size_t i = 0; i < a.pts.size(); ++i)
        if (!same_pt(a.pts[i], b.pts[i])) {
            fwd = false;
            break;
        }
    if (fwd) return true;
    const std::size_t n = a.pts.size();
    for (std::size_t i = 0; i < n; ++i)
        if (!same_pt(a.pts[i], b.pts[n - 1 - i])) return false;
    return true;
}

// O(1) amortized exact deduplication index for FixedWire, invariant under polyline reversal.
struct WireDedupIndex {
    std::unordered_map<uint64_t, std::vector<std::size_t>> buckets;

    static uint64_t make_key(int net, int layer, std::size_t npts, int64_t ax, int64_t ay, int64_t bx, int64_t by) {
        if (bx < ax || (bx == ax && by < ay)) {
            std::swap(ax, bx);
            std::swap(ay, by);
        }
        uint64_t h = 0xcbf29ce484222325ULL;
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(net)));
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(layer)));
        h = hash_mix(h, static_cast<uint64_t>(npts));
        h = hash_mix(h, static_cast<uint64_t>(ax));
        h = hash_mix(h, static_cast<uint64_t>(ay));
        h = hash_mix(h, static_cast<uint64_t>(bx));
        h = hash_mix(h, static_cast<uint64_t>(by));
        return h;
    }

    bool contains(const std::vector<FixedWire>& wires, const FixedWire& cand) const {
        if (cand.pts.size() < 2) return false;
        const int64_t ax = qcell(cand.pts.front().x), ay = qcell(cand.pts.front().y);
        const int64_t bx = qcell(cand.pts.back().x), by = qcell(cand.pts.back().y);
        for (int dax = -1; dax <= 1; ++dax)
            for (int day = -1; day <= 1; ++day)
                for (int dbx = -1; dbx <= 1; ++dbx)
                    for (int dby = -1; dby <= 1; ++dby) {
                        const uint64_t k = make_key(cand.net, cand.layer, cand.pts.size(), ax + dax, ay + day, bx + dbx,
                                                    by + dby);
                        auto it = buckets.find(k);
                        if (it == buckets.end()) continue;
                        for (std::size_t idx : it->second)
                            if (wires_equal(wires[idx], cand)) return true;
                    }
        return false;
    }

    void insert(const FixedWire& w, std::size_t idx) {
        if (w.pts.size() < 2) return;
        const uint64_t k = make_key(w.net, w.layer, w.pts.size(), qcell(w.pts.front().x), qcell(w.pts.front().y),
                                    qcell(w.pts.back().x), qcell(w.pts.back().y));
        buckets[k].push_back(idx);
    }
};

// O(1) amortized exact deduplication index for FixedVia.
struct ViaDedupIndex {
    std::unordered_map<uint64_t, std::vector<std::size_t>> buckets;

    static uint64_t make_key(int net, int padstack, int64_t qx, int64_t qy) {
        uint64_t h = 0xcbf29ce484222325ULL;
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(net)));
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(padstack)));
        h = hash_mix(h, static_cast<uint64_t>(qx));
        h = hash_mix(h, static_cast<uint64_t>(qy));
        return h;
    }

    bool contains(const std::vector<FixedVia>& vias, const FixedVia& cand) const {
        const int64_t qx = qcell(cand.pos.x), qy = qcell(cand.pos.y);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy) {
                const uint64_t k = make_key(cand.net, cand.padstack, qx + dx, qy + dy);
                auto it = buckets.find(k);
                if (it == buckets.end()) continue;
                for (std::size_t idx : it->second) {
                    const FixedVia& v = vias[idx];
                    if (v.net == cand.net && v.padstack == cand.padstack && same_pt(v.pos, cand.pos)) return true;
                }
            }
        return false;
    }

    void insert(const FixedVia& v, std::size_t idx) {
        const uint64_t k = make_key(v.net, v.padstack, qcell(v.pos.x), qcell(v.pos.y));
        buckets[k].push_back(idx);
    }
};

void normalize_dsn_padstack_span(ViaPadstack& ps, int nl) {
    if (nl < 2 || ps.layer_from >= 0 || ps.layer_to >= 0) return;
    const LayerSpan tb = normalize_span(ps.top, ps.bot);
    if (!tb.valid(nl) || tb.is_full_through(nl)) return;
    ps.layer_from = tb.from;
    ps.layer_to = tb.to;
    if (ps.kind == ViaKind::Through) ps.kind = tb.touches_outer(nl) ? ViaKind::Blind : ViaKind::Buried;
}

double quantize_to_board_ses(double um, double upu) {
    if (!(upu > 0.0) || !std::isfinite(upu)) return um;
    return static_cast<double>(std::llround(um * upu)) / upu;
}

int find_or_add_padstack(Board& board, const std::string& name, const std::map<std::string, const SesPadstack*>& ses_ps,
                         std::string& why) {
    // Authoritative padstack definitions already on the board always win; normalize any
    // DSN partial-span top/bot metadata into explicit span/kind so resolve_via_span() and
    // --pcb-out never expand a blind/buried padstack into a full-stack through via.
    const int nl = static_cast<int>(board.layers.size());
    for (std::size_t i = 0; i < board.vias.size(); ++i)
        if (board.vias[i].name == name) {
            normalize_dsn_padstack_span(board.vias[i], nl);
            return static_cast<int>(i);
        }

    auto it = ses_ps.find(name);
    if (it == ses_ps.end() || it->second->diameter_um <= 0) {
        why = "via with unknown padstack '" + name + "' ignored";
        return -1;
    }
    const SesPadstack& sp = *it->second;
    if (!sp.unsupported_reason.empty()) {
        why = "session-only padstack '" + name + "' rejected (" + sp.unsupported_reason + ")";
        return -1;
    }
    if (!(sp.drill_um > 0.0) || !valid_length_um(sp.drill_um) || sp.drill_um >= sp.diameter_um) {
        why = "session-only padstack '" + name + "' rejected (unrecognized or invalid drill diameter)";
        return -1;
    }

    int lo = nl;
    int hi = -1;
    bool all_layers = false;
    for (const auto& lname : sp.layers) {
        if (lname == "signal" || lname == "power" || lname == "pcb") {
            all_layers = true;
            continue;
        }
        const int li = board.layer_index(lname);
        if (li < 0) {
            why = "session-only padstack '" + name + "' rejected (unknown layer '" + lname + "')";
            return -1;
        }
        lo = std::min(lo, li);
        hi = std::max(hi, li);
    }
    if (all_layers) {
        lo = 0;
        hi = nl > 0 ? nl - 1 : 0;
    }
    if (hi < lo) {
        why = "session-only padstack '" + name + "' rejected (no valid copper layers)";
        return -1;
    }
    if (nl >= 2 && lo == hi) {
        why = "session-only padstack '" + name + "' rejected (single-layer span cannot connect layers)";
        return -1;
    }

    const LayerSpan span = normalize_span(lo, hi);
    ViaPadstack vp;
    vp.name = sp.name;
    vp.diameter = sp.diameter_um;
    vp.drill = sp.drill_um;
    vp.top = span.from;
    vp.bot = span.to;
    vp.layer_from = span.from;
    vp.layer_to = span.to;
    if (nl <= 1 || span.is_full_through(nl))
        vp.kind = ViaKind::Through;
    else if (span.touches_outer(nl))
        vp.kind = ViaKind::Blind;
    else
        vp.kind = ViaKind::Buried;

    board.vias.push_back(std::move(vp));
    return static_cast<int>(board.vias.size()) - 1;
}

bool check_via_static(const detail::StaticChecker& checker, const Board& board, const FixedVia& fv,
                      const ViaPadstack& ps, std::vector<Violation>& viols) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan sp = (ps.backdrill_from >= 0 && ps.backdrill_to >= 0) ? effective_via_span(board, ps)
                                                                          : resolve_via_span(board, fv);
    const Shape circle = Shape::circle(fv.pos, ps.diameter * 0.5);
    // When via-in-pad policy explicitly permits via-in-multilayer-pad (already validated by
    // check_via_policies() for this via), honor it by filtering out StaticChecker's unconditional
    // same-net "via drilled into a through-hole pad" check while keeping all hole-spacing and
    // clearance checks intact (matching verify_routes_span_aware()).
    const bool vip_allows_th =
        board.via_span_rules.via_in_pad.active() && board.via_span_rules.via_in_pad.allow_through_hole_pad;
    auto filter_vip_th = [&]() {
        if (!vip_allows_th) return;
        viols.erase(std::remove_if(viols.begin(), viols.end(),
                                   [&](const Violation& v) {
                                       return v.net_a == fv.net && v.net_b == fv.net &&
                                              v.what.find("via drilled into a through-hole pad") != std::string::npos;
                                   }),
                    viols.end());
    };
    viols.clear();
    if (nl <= 1 || sp.is_full_through(nl)) {
        checker.check(fv.net, -1, true, circle, ps.drill, viols);
        filter_vip_th();
    } else {
        for (int l = sp.from; l <= sp.to; ++l) {
            checker.check(fv.net, l, true, circle, ps.drill, viols);
            filter_vip_th();
            if (!viols.empty()) break;
        }
    }
    return viols.empty();
}

bool pad_is_multilayer_for_via(const Pad& pad, int nl) {
    if (nl <= 1) return false;
    int first = -2;
    for (const auto& c : pad.copper) {
        if (c.layer < 0) return true;
        if (c.layer >= nl) continue;
        if (first == -2) first = c.layer;
        else if (first != c.layer) return true;
    }
    return false;
}

bool check_via_policies(const Board& board, const FixedVia& fv, const ViaPadstack& ps, std::string& reason) {
    const ViaSpanRules& rules = board.via_span_rules;
    if (!rules.enabled()) return true;
    const int nl = static_cast<int>(board.layers.size());
    const ViaKind kind = resolve_via_kind(board, fv);
    const LayerSpan raw_span = resolve_via_span(board, fv);
    const LayerSpan eff_span = effective_via_span(board, ps);
    const std::string& net_class =
        (fv.net >= 0 && static_cast<std::size_t>(fv.net) < board.nets.size())
            ? board.nets[static_cast<std::size_t>(fv.net)].class_name
            : std::string{};
    const DrillPairRule* matched = match_drill_pair(rules, kind, raw_span, net_class, nl);
    if (rules.enforce_drill_pairs && !matched) {
        reason = "via " + std::string(via_kind_name(kind)) + " [" + std::to_string(raw_span.from) + "," +
                 std::to_string(raw_span.to) + "] is not in allowed drill-pair rules";
        return false;
    }
    constexpr double kTol = 1e-3;
    if (matched) {
        if (matched->min_diameter_um > 0.0 && ps.diameter < matched->min_diameter_um - kTol) {
            reason = "via diameter below drill-pair minimum";
            return false;
        }
        if (matched->min_drill_um > 0.0 && ps.drill > 0.0 && ps.drill < matched->min_drill_um - kTol) {
            reason = "via drill below drill-pair minimum";
            return false;
        }
    }
    if (rules.via_in_pad.active() && fv.net >= 0 && static_cast<std::size_t>(fv.net) < board.nets.size()) {
        const double drill_r = ps.drill > 0.0 ? ps.drill * 0.5 : 0.0;
        const double via_r = ps.diameter * 0.5;
        for (int pi : board.nets[static_cast<std::size_t>(fv.net)].pads) {
            if (pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size()) continue;
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            const bool multi = pad_is_multilayer_for_via(pad, nl);
            bool hits = false;
            for (const auto& cs : pad.copper) {
                const LayerSpan pspan =
                    cs.layer < 0 ? LayerSpan{0, std::max(0, nl - 1)} : LayerSpan{cs.layer, cs.layer};
                if (!spans_overlap(eff_span, pspan)) continue;
                const double d = dist_point_shape(fv.pos, cs.shape);
                if (d < drill_r + kTol || (multi && d < via_r + kTol)) {
                    hits = true;
                    break;
                }
            }
            if (!hits) continue;
            const ViaInPadDecision dec =
                evaluate_via_in_pad(board, pad, fv.net, multi, ps.plugged_or_capped, rules.via_in_pad);
            if (!dec.allowed) {
                reason = dec.reason;
                return false;
            }
        }
    }
    return true;
}

// Deterministic spatial index of already-accepted session imports so inter-import copper,
// drill-spacing, and via-pair rules are enforced in O(1) amortized time with bounded memory.
struct AcceptedImportIndex {
    struct Item {
        int net = -1;
        LayerSpan span;
        Shape shape;
        Box bbox;
        Vec2 center;
        double drill = 0.0;
        double clearance = 0.0;
        bool is_via = false;
        ViaKind via_kind = ViaKind::Through;
    };

    static constexpr double kCellUm = 2000.0;
    static constexpr double kTolUm = 1e-3;
    static constexpr int64_t kMaxCellsPerItem = 64;
    static constexpr int64_t kMaxCellsPerQuery = 1024;
    std::vector<Item> items;
    std::unordered_map<uint64_t, std::vector<std::size_t>> grid;
    std::vector<std::size_t> large_items;
    mutable std::vector<uint32_t> visited;
    mutable uint32_t stamp = 0;
    double max_clearance = 0.0;
    double max_drill_r = 0.0;

    static bool boxes_overlap(const Box& a, const Box& b) {
        return !(a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0);
    }
    static bool import_too_close(double gap, double need) { return gap < need - kTolUm || gap <= kZeroGap; }
    static int64_t cell_of(double v) { return static_cast<int64_t>(std::floor(v / kCellUm)); }
    static uint64_t cell_key(int64_t cx, int64_t cy) {
        return hash_mix(hash_mix(0xcbf29ce484222325ULL, static_cast<uint64_t>(cx)), static_cast<uint64_t>(cy));
    }

    void insert(Item item) {
        item.bbox = item.shape.bbox();
        const std::size_t idx = items.size();
        const Box b = item.bbox;
        items.push_back(std::move(item));
        visited.push_back(0);
        max_clearance = std::max(max_clearance, items[idx].clearance);
        if (items[idx].drill > 0.0) max_drill_r = std::max(max_drill_r, items[idx].drill * 0.5);
        const double fx0 = std::floor(b.x0 / kCellUm);
        const double fx1 = std::floor(b.x1 / kCellUm);
        const double fy0 = std::floor(b.y0 / kCellUm);
        const double fy1 = std::floor(b.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > static_cast<double>(kMaxCellsPerItem) ||
            fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            large_items.push_back(idx);
            return;
        }
        const auto x0 = static_cast<int64_t>(fx0), x1 = static_cast<int64_t>(fx1);
        const auto y0 = static_cast<int64_t>(fy0), y1 = static_cast<int64_t>(fy1);
        for (int64_t cx = x0; cx <= x1; ++cx)
            for (int64_t cy = y0; cy <= y1; ++cy) grid[cell_key(cx, cy)].push_back(idx);
    }

    template <typename Fn>
    bool query_box(const Box& q, Fn&& fn) const {
        if (items.empty()) return true;
        if (++stamp == 0) {
            std::fill(visited.begin(), visited.end(), 0);
            stamp = 1;
        }
        const double fx0 = std::floor(q.x0 / kCellUm);
        const double fx1 = std::floor(q.x1 / kCellUm);
        const double fy0 = std::floor(q.y0 / kCellUm);
        const double fy1 = std::floor(q.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > static_cast<double>(kMaxCellsPerQuery) ||
            fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            for (std::size_t idx = 0; idx < items.size(); ++idx) {
                if (!boxes_overlap(q, items[idx].bbox)) continue;
                if (!fn(items[idx])) return false;
            }
            return true;
        }
        for (std::size_t idx : large_items) {
            if (visited[idx] == stamp) continue;
            visited[idx] = stamp;
            if (!boxes_overlap(q, items[idx].bbox)) continue;
            if (!fn(items[idx])) return false;
        }
        const auto x0 = static_cast<int64_t>(fx0), x1 = static_cast<int64_t>(fx1);
        const auto y0 = static_cast<int64_t>(fy0), y1 = static_cast<int64_t>(fy1);
        for (int64_t cx = x0; cx <= x1; ++cx) {
            for (int64_t cy = y0; cy <= y1; ++cy) {
                auto it = grid.find(cell_key(cx, cy));
                if (it == grid.end()) continue;
                for (std::size_t idx : it->second) {
                    if (visited[idx] == stamp) continue;
                    visited[idx] = stamp;
                    if (!boxes_overlap(q, items[idx].bbox)) continue;
                    if (!fn(items[idx])) return false;
                }
            }
        }
        return true;
    }

    bool check_wire(int net, int layer, const Shape& seg, double clearance, double hole_clr, std::string& reason) const {
        const double pad = std::max({clearance, max_clearance, max_drill_r + hole_clr}) + 1.0;
        const Box q = seg.bbox().inflated(pad);
        return query_box(q, [&](const Item& o) {
            if (o.net == net || !via_touches_layer(o.span, layer)) return true;
            const double need_cu = std::max(clearance, o.clearance);
            if (import_too_close(dist_shape_shape(seg, o.shape), need_cu)) {
                reason = "inter-import copper clearance violation";
                return false;
            }
            if (o.drill > 0.0 && dist_point_shape(o.center, seg) < 0.5 * o.drill + hole_clr - kTolUm) {
                reason = "inter-import hole clearance violation";
                return false;
            }
            return true;
        });
    }

    bool check_via(const Board& board, int net, ViaKind via_kind, LayerSpan span, Vec2 pos, const Shape& circle,
                   double drill, double clearance, double hole_clr, const RouterOptions& opt, std::string& reason) const {
        const double dr = drill > 0.0 ? drill * 0.5 : 0.0;
        const double align_tol = board.via_span_rules.stack_alignment_tol_um;
        double max_stagger = board.via_span_rules.min_stagger_um;
        for (const auto& dp : board.via_span_rules.drill_pairs) max_stagger = std::max(max_stagger, dp.min_stagger_um);
        const double pad = std::max({clearance, max_clearance, dr + hole_clr, max_drill_r + hole_clr,
                                     dr + max_drill_r + opt.hole_gap(false), circle.r * 2.0, max_stagger, align_tol}) +
                           1.0;
        const Box q = circle.bbox().inflated(pad);
        const int nl = static_cast<int>(board.layers.size());
        const std::string& net_class =
            (net >= 0 && static_cast<std::size_t>(net) < board.nets.size())
                ? board.nets[static_cast<std::size_t>(net)].class_name
                : std::string{};
        return query_box(q, [&](const Item& o) {
            if (!spans_overlap(span, o.span)) return true;
            if (o.is_via) {
                const double hole_to_hole = opt.hole_gap(o.net == net);
                // Match verify.cpp: same-net adjacent micro-vias follow stack/stagger rules.
                if (o.net == net && via_kind == ViaKind::Micro && o.via_kind == ViaKind::Micro &&
                    spans_adjacent(span, o.span)) {
                    const DrillPairRule* ra = match_drill_pair(board.via_span_rules, via_kind, span, net_class, nl);
                    const DrillPairRule* rb =
                        match_drill_pair(board.via_span_rules, o.via_kind, o.span, net_class, nl);
                    bool allow_stack = board.via_span_rules.allow_stacked_microvias;
                    int max_stack = board.via_span_rules.max_stacked_microvias;
                    double min_stagger = board.via_span_rules.min_stagger_um;
                    for (const DrillPairRule* r : {ra, rb}) {
                        if (!r) continue;
                        allow_stack = allow_stack && r->allow_stacked;
                        max_stack = std::min(max_stack, r->max_stacked_microvias);
                        min_stagger = std::max(min_stagger, r->min_stagger_um);
                    }
                    const double dist = norm(pos - o.center);
                    if (dist <= align_tol) {
                        if (!allow_stack || max_stack < 2) {
                            reason = "inter-import stacked micro-vias forbidden";
                            return false;
                        }
                    } else {
                        const double req =
                            min_stagger > 0.0
                                ? min_stagger
                                : std::max(circle.r + o.shape.r, 0.5 * (drill + o.drill) + hole_to_hole);
                        if (dist < req - kTolUm) {
                            reason = "inter-import staggered micro-vias too close";
                            return false;
                        }
                    }
                    return true;
                }
                // Match verify.cpp: via-to-via hole-to-hole spacing applies to both same-net and foreign-net vias.
                if (drill > 0.0 && o.drill > 0.0 &&
                    norm(pos - o.center) < dr + 0.5 * o.drill + hole_to_hole - kTolUm) {
                    reason = "inter-import hole-to-hole clearance violation";
                    return false;
                }
                if (o.net == net) {
                    if (norm(pos - o.center) < circle.r + o.shape.r - kTolUm) {
                        reason = "inter-import overlapping vias";
                        return false;
                    }
                    return true;
                }
            }
            if (o.net == net) return true;
            const double need_cu = std::max(clearance, o.clearance);
            if (import_too_close(dist_shape_shape(circle, o.shape), need_cu)) {
                reason = "inter-import copper clearance violation";
                return false;
            }
            if (drill > 0.0 && dist_point_shape(pos, o.shape) < dr + hole_clr - kTolUm) {
                reason = "inter-import hole clearance violation";
                return false;
            }
            if (o.drill > 0.0 && dist_point_shape(o.center, circle) < 0.5 * o.drill + hole_clr - kTolUm) {
                reason = "inter-import hole clearance violation";
                return false;
            }
            return true;
        });
    }
};

std::vector<double> compute_current_width_floors(const Board& board, const RouterOptions& opt) {
    std::vector<double> floors(board.nets.size(), 0.0);
    if (opt.net_currents.empty() || board.layers.empty()) return floors;
    const KiCadStackup stackup = build_effective_stackup(board, opt);
    const int nl = static_cast<int>(board.layers.size());
    std::vector<uint8_t> planned_plane_net(board.nets.size(), 0);
    std::vector<uint8_t> plane_wire_barred(static_cast<std::size_t>(nl), 0);
    if (opt.auto_planes || !opt.plane_specs.empty()) {
        const PowerPlanePlanReport plan = plan_power_planes(board, opt);
        for (const auto& pz : plan.zones) {
            if (pz.net >= 0 && static_cast<std::size_t>(pz.net) < planned_plane_net.size())
                planned_plane_net[static_cast<std::size_t>(pz.net)] = 1;
            if (pz.layer > 0 && pz.layer < nl - 1 && pz.topology == PlaneTopology::Whole)
                plane_wire_barred[static_cast<std::size_t>(pz.layer)] = 1;
        }
    }
    std::vector<int> cand_layers;
    for (int l = 0; l < nl; ++l) {
        if (!plane_wire_barred[static_cast<std::size_t>(l)]) cand_layers.push_back(l);
    }
    if (cand_layers.empty()) {
        for (int l = 0; l < nl; ++l) cand_layers.push_back(l);
    }
    std::vector<uint8_t> seen(board.nets.size(), 0);
    for (const NetCurrentSpec& spec : opt.net_currents) {
        const int ni = board.net_index(spec.net);
        if (ni < 0 || static_cast<std::size_t>(ni) >= board.nets.size()) continue;
        if (seen[static_cast<std::size_t>(ni)] || planned_plane_net[static_cast<std::size_t>(ni)]) continue;
        seen[static_cast<std::size_t>(ni)] = 1;
        const ReconciledNetDemands rd = reconcile_net_current_demands(board, ni, opt);
        if (rd.has_disjoint_multi_conn) continue;
        const Net& wn = board.nets[static_cast<std::size_t>(ni)];
        const double nominal_w = wn.width > 0.0 ? wn.width : board.default_width;
        for (const auto& dem : rd.demands) {
            CurrentSizingConfig cfg;
            cfg.delta_t_c = dem.temp_rise_c;
            cfg.ambient_temp_c = dem.ambient_temp_c;
            bool all_ok = true;
            double worst_elec_w = 0.0;
            for (int l : cand_layers) {
                const bool is_outer = (l == 0 || l == nl - 1);
                const TraceSizingResult tsr =
                    required_width_for_layer_um(dem.current_a, stackup, board.layers[static_cast<std::size_t>(l)].name,
                                                is_outer, cfg);
                if (!tsr.resolved) {
                    all_ok = false;
                    break;
                }
                worst_elec_w = std::max(worst_elec_w, tsr.width_um);
            }
            if (!all_ok || worst_elec_w <= 0.0) continue;
            const WidthFloorResult wf =
                apply_width_floors_and_ses_ceil(nominal_w, wn.min_width, worst_elec_w, board.units_per_um());
            if (wf.resolved) floors[static_cast<std::size_t>(ni)] = std::max(floors[static_cast<std::size_t>(ni)], wf.encoded_um);
        }
    }
    return floors;
}

void validate_ses_data(const SesData& ses) {
    for (const auto& sp : ses.padstacks) {
        if (!std::isfinite(sp.diameter_um) || sp.diameter_um < 0.0 || sp.diameter_um > kMaxLengthUm) {
            throw std::invalid_argument("initial session padstack '" + sp.name + "' diameter is out of range");
        }
        if (!std::isfinite(sp.drill_um) || sp.drill_um < 0.0 || sp.drill_um > kMaxLengthUm) {
            throw std::invalid_argument("initial session padstack '" + sp.name + "' drill is out of range");
        }
    }
    for (const auto& sw : ses.wires) {
        if (!valid_length_um(sw.width_um) || sw.width_um <= 0.0) {
            throw std::invalid_argument("initial session wire on net '" + sw.net + "' has invalid width");
        }
        for (const Vec2& pt : sw.pts) {
            if (!valid_coord_um(pt.x) || !valid_coord_um(pt.y)) {
                throw std::invalid_argument("initial session wire on net '" + sw.net + "' has out-of-range coordinate");
            }
        }
    }
    for (const auto& sv : ses.vias) {
        if (!valid_coord_um(sv.pos.x) || !valid_coord_um(sv.pos.y)) {
            throw std::invalid_argument("initial session via on net '" + sv.net + "' has out-of-range coordinate");
        }
    }
}

// Tracks ownership of claimable unowned solder-mask apertures during import using the exact
// face- and via-span-aware contact rules of verify.cpp::contested_mask_claims().
struct ClaimableMaskTracker {
    struct Aperture {
        const Keepout* ko = nullptr;
        double reach = 0.0;
        double via_reach = 0.0;
        Box box;
        int owner_net = -1;
    };
    std::vector<Aperture> apertures;

    explicit ClaimableMaskTracker(const Board& board) {
        for (const auto& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::Mask || !ko.claimable) continue;
            const double reach = std::max(0.0, ko.clearance);
            const double via_reach = std::max(reach, ko.via_clearance);
            apertures.push_back({&ko, reach, via_reach, ko.shape.bbox().inflated(via_reach + 1.0), -1});
        }
    }

    static bool touches(const Aperture& ap, int layer, const Shape& s, bool is_via, LayerSpan vspan) {
        if (!is_via && layer >= 0 && ap.ko->layer >= 0 && layer != ap.ko->layer) return false;
        if (is_via && ap.ko->layer >= 0 && !via_touches_layer(vspan, ap.ko->layer)) return false;
        const Box sb = s.bbox();
        if (sb.x1 < ap.box.x0 || sb.x0 > ap.box.x1 || sb.y1 < ap.box.y0 || sb.y0 > ap.box.y1) return false;
        return AcceptedImportIndex::import_too_close(dist_shape_shape(s, ap.ko->shape), is_via ? ap.via_reach : ap.reach);
    }

    bool check(const Board& board, int net, int layer, const Shape& s, bool is_via, LayerSpan vspan,
               std::vector<std::size_t>& touched_out, std::string& reason) const {
        for (std::size_t i = 0; i < apertures.size(); ++i) {
            const Aperture& ap = apertures[i];
            if (!touches(ap, layer, s, is_via, vspan)) continue;
            if (ap.owner_net >= 0 && ap.owner_net != net) {
                reason = "solder-mask aperture " + (ap.ko->name.empty() ? std::string("<unnamed>") : ap.ko->name) +
                         " already claimed by net '" + board.nets[static_cast<std::size_t>(ap.owner_net)].name + "'";
                return false;
            }
            touched_out.push_back(i);
        }
        return true;
    }

    void claim(const std::vector<std::size_t>& touched, int net) {
        for (std::size_t i : touched) {
            if (apertures[i].owner_net < 0) apertures[i].owner_net = net;
        }
    }
};

}  // namespace

SesData read_ses(std::string_view text) {
    const SNode root = parse_sexpr(text);
    if (root.head() != "session" && root.head() != "SESSION")
        throw ParseError("not a Specctra session: expected (session ...), found (" + root.head() + " ...)", root.line);

    SesData out;
    if (root.size() > 1 && !root.items[1].is_list) out.session_name = root.items[1].atom;
    if (const SNode* bd = root.find("base_design")) out.base_design = bd->atom_at(1);

    const SNode* routes = root.find("routes");
    if (!routes) throw ParseError("missing (routes ...) section in session", root.line);

    const SNode* res = routes->find("resolution");
    if (!res) res = root.find("resolution");
    if (res) {
        out.resolution_unit = res->atom_at(1);
        out.resolution_value = res->number_at(2);
        if (unit_to_um(out.resolution_unit) == 0)
            throw ParseError("unknown session resolution unit '" + out.resolution_unit + "'", res->line);
        if (!std::isfinite(out.resolution_value) || out.resolution_value <= 0)
            throw ParseError("session resolution must be positive", res->line);
    }

    const double um_per_res_unit = unit_to_um(out.resolution_unit);
    const double upu = out.resolution_value / um_per_res_unit;  // session units per micrometre
    auto to_um = [upu](double raw) { return raw / upu; };

    if (const SNode* lib = routes->find("library_out")) {
        for (const SNode* ps : lib->find_all("padstack")) {
            SesPadstack sp;
            sp.name = ps->atom_at(1);
            const double drill = via_drill_from_name(sp.name);
            sp.drill_um = (std::isfinite(drill) && valid_length_um(drill)) ? drill : 0.0;
            bool have_dia = false;
            for (const SNode* sh : ps->find_all("shape")) {
                const SNode* c = sh->find("circle");
                if (!c) {
                    if (sp.unsupported_reason.empty()) sp.unsupported_reason = "non-circular padstack shape";
                    continue;
                }
                const std::string& layer = c->atom_at(1);
                const double d_um = to_um(c->number_at(2));
                if (!valid_length_um(d_um) || d_um <= 0)
                    throw ParseError("padstack '" + sp.name + "' diameter is out of range", c->line);
                if (c->size() >= 5) {
                    const double ox = to_um(c->number_at(3));
                    const double oy = to_um(c->number_at(4));
                    if (!valid_coord_um(ox) || !valid_coord_um(oy))
                        throw ParseError("padstack '" + sp.name + "' circle offset is out of range", c->line);
                    if ((std::abs(ox) > kDedupTolUm || std::abs(oy) > kDedupTolUm) && sp.unsupported_reason.empty())
                        sp.unsupported_reason = "offset padstack circle";
                }
                if (have_dia && std::abs(d_um - sp.diameter_um) > kDedupTolUm && sp.unsupported_reason.empty())
                    sp.unsupported_reason = "non-uniform layer diameters";
                if (!have_dia) {
                    sp.diameter_um = d_um;
                    have_dia = true;
                }
                sp.layers.push_back(layer);
            }
            out.padstacks.push_back(std::move(sp));
        }
    }

    const SNode* net_out = routes->find("network_out");
    if (!net_out) return out;

    for (const SNode* net : net_out->find_all("net")) {
        const std::string& net_name = net->atom_at(1);
        for (const SNode* wire : net->find_all("wire")) {
            bool found_path = false;
            for (const auto& item : wire->items) {
                if (!item.is_list) continue;
                if (item.head() != "path" && item.head() != "polyline_path") continue;
                found_path = true;
                SesWire sw;
                sw.net = net_name;
                sw.layer = item.atom_at(1);
                sw.width_um = to_um(item.number_at(2));
                if (!valid_length_um(sw.width_um) || sw.width_um <= 0)
                    throw ParseError("wire width is out of range", item.line);
                std::vector<double> raw_coords;
                for (std::size_t i = 3; i < item.size(); ++i) {
                    if (item.items[i].is_list) continue;
                    double coord = 0;
                    if (!parse_number(item.items[i].atom, coord))
                        throw ParseError("expected numeric wire coordinate, got '" + item.items[i].atom + "'",
                                         item.items[i].line);
                    raw_coords.push_back(coord);
                }
                if (raw_coords.size() < 4 || (raw_coords.size() % 2) != 0)
                    throw ParseError("wire path requires at least two (x, y) coordinate pairs", item.line);
                sw.pts.reserve(raw_coords.size() / 2);
                for (std::size_t i = 0; i < raw_coords.size(); i += 2) {
                    const double x = to_um(raw_coords[i]);
                    const double y = to_um(raw_coords[i + 1]);
                    if (!valid_coord_um(x) || !valid_coord_um(y))
                        throw ParseError("wire coordinate is out of range", item.line);
                    sw.pts.push_back({x, y});
                }
                out.wires.push_back(std::move(sw));
            }
            if (!found_path) {
                throw ParseError("wire on net '" + net_name + "' has no supported (path ...) or (polyline_path ...) geometry",
                                 wire->line);
            }
        }
        for (const SNode* via : net->find_all("via")) {
            SesVia sv;
            sv.net = net_name;
            sv.padstack = via->atom_at(1);
            const double x = to_um(via->number_at(2));
            const double y = to_um(via->number_at(3));
            if (!valid_coord_um(x) || !valid_coord_um(y))
                throw ParseError("via coordinate is out of range", via->line);
            sv.pos = {x, y};
            out.vias.push_back(std::move(sv));
        }
    }

    return out;
}

SesData read_ses_file(const std::string& path) { return read_ses(read_file(path)); }

InitialSessionStats apply_initial_session(Board& board, const SesData& ses, const RouterOptions& opt) {
    // Validate all caller-supplied SesData dimensions and coordinates BEFORE mutating `board`
    // or reaching spatial-index float-to-int conversions.
    validate_ses_data(ses);

    InitialSessionStats stats;
    std::map<std::string, const SesPadstack*> ses_ps;
    for (const auto& sp : ses.padstacks) ses_ps[sp.name] = &sp;

    // A Specctra .ses is a full snapshot of net-owned board wiring: retain netless (net < 0)
    // fixed copper that .ses cannot represent and reconcile net-owned fixed copper against `ses`
    // so copper removed by --reroute-nets or --drop-dangling in the saved session is not restored.
    // Keep each protected net in the static geometry. Ignore its session replacements.
    const auto protected_net = [&](int net) {
        return net >= 0 && static_cast<std::size_t>(net) < board.nets.size() &&
               std::find(opt.protected_nets.begin(), opt.protected_nets.end(), board.nets[net].name) !=
                   opt.protected_nets.end();
    };
    std::vector<FixedWire> netless_wires;
    for (auto& w : board.fixed_wires) {
        if (w.net < 0 || protected_net(w.net)) netless_wires.push_back(std::move(w));
        else ++stats.wires_replaced;
    }
    std::vector<FixedVia> netless_vias;
    for (auto& v : board.fixed_vias) {
        if (v.net < 0 || protected_net(v.net)) netless_vias.push_back(std::move(v));
        else ++stats.vias_replaced;
    }
    board.fixed_wires = std::move(netless_wires);
    board.fixed_vias = std::move(netless_vias);

    // Validate imported copper against the current board's pads, keepouts (including --obstacle-zones
    // pour keepouts), outline, edge, holes, and netless copper using the board's exact rules.
    RouterOptions check_opt = opt;
    check_opt.clearance_margin_um = 0.0;
    check_opt.routed_margin_um = 0.0;
    const std::size_t orig_keepout_count = board.keepouts.size();
    if (opt.obstacle_zones && !board.planes.empty()) {
        detail::build_obstacle_zone_keepouts(board, board.planes.size(), board.keepouts, nullptr);
    }
    const detail::StaticChecker checker(board, check_opt);
    board.keepouts.resize(orig_keepout_count);

    const std::vector<double> current_width_floors = compute_current_width_floors(board, opt);
    const double out_upu = board.units_per_um();

    WireDedupIndex wire_index;
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) wire_index.insert(board.fixed_wires[i], i);
    ViaDedupIndex via_index;
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) via_index.insert(board.fixed_vias[i], i);
    AcceptedImportIndex import_index;
    ClaimableMaskTracker mask_tracker(board);

    std::vector<Violation> viols;
    std::vector<std::size_t> touched_masks;
    for (const auto& sw : ses.wires) {
        const int net = board.net_index(sw.net);
        if (protected_net(net)) {
            ++stats.wires_skipped;
            continue;
        }
        if (net < 0) {
            ++stats.wires_skipped;
            stats.warnings.push_back("wire on unknown net '" + sw.net + "' ignored");
            continue;
        }
        const int layer = board.layer_index(sw.layer);
        if (layer < 0) {
            ++stats.wires_skipped;
            stats.warnings.push_back("wire on unknown layer '" + sw.layer + "' ignored");
            continue;
        }
        if (sw.pts.size() < 2) {
            ++stats.wires_skipped;
            stats.warnings.push_back("degenerate wire on net '" + sw.net + "' ignored");
            continue;
        }
        FixedWire fw;
        fw.net = net;
        fw.layer = layer;
        // Quantize imported wire geometry to the board's SES output resolution before validating
        // clearances and floors so finer-resolution sessions cannot pass before rounding below DRC.
        fw.width = quantize_to_board_ses(sw.width_um, out_upu);
        if (!(fw.width > 0.0)) {
            ++stats.wires_skipped;
            ++stats.wires_invalid;
            stats.warnings.push_back("wire on net '" + sw.net + "' rejected (width rounds to 0 at board resolution)");
            continue;
        }
        fw.pts.reserve(sw.pts.size());
        for (const Vec2& pt : sw.pts) {
            fw.pts.push_back({quantize_to_board_ses(pt.x, out_upu), quantize_to_board_ses(pt.y, out_upu)});
        }
        if (wire_index.contains(board.fixed_wires, fw)) continue;

        // Enforce only explicit minimum-width floors (Net::min_width from --net-width-um /
        // --class-width-um, plus IPC-2152 current-derived floors from --net-current / --currents-file),
        // preserving valid router neckdowns and sub-nominal user tracks. Use only a negligible
        // floating-point epsilon (not the 0.25 um dedup tolerance) so undersized wires never pass.
        const Net& net_info = board.nets[static_cast<std::size_t>(net)];
        const double width_floor = std::max(net_info.min_width, current_width_floors[static_cast<std::size_t>(net)]);
        if (width_floor > 0.0 && fw.width + 1e-9 < width_floor) {
            ++stats.wires_skipped;
            ++stats.wires_invalid;
            stats.warnings.push_back("wire on net '" + sw.net + "' rejected (width " +
                                     std::to_string(static_cast<int>(std::llround(fw.width))) +
                                     " um below minimum width floor " +
                                     std::to_string(static_cast<int>(std::llround(width_floor))) + " um)");
            continue;
        }

        const double clr = detail::net_clearance(board, fw.net, check_opt);
        bool valid = true;
        std::string reason;
        touched_masks.clear();
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            const Shape seg = Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5);
            viols.clear();
            checker.check(fw.net, fw.layer, false, seg, 0.0, viols);
            if (!viols.empty()) {
                valid = false;
                reason = viols.front().what;
                break;
            }
            if (!import_index.check_wire(fw.net, fw.layer, seg, clr, check_opt.hole_clearance_um, reason)) {
                valid = false;
                break;
            }
            if (!mask_tracker.check(board, fw.net, fw.layer, seg, false, LayerSpan{fw.layer, fw.layer},
                                    touched_masks, reason)) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            ++stats.wires_skipped;
            ++stats.wires_invalid;
            stats.warnings.push_back("wire on net '" + sw.net + "' rejected against current board (" + reason + ")");
            continue;
        }

        mask_tracker.claim(touched_masks, fw.net);
        const std::size_t idx = board.fixed_wires.size();
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            import_index.insert({fw.net, LayerSpan{fw.layer, fw.layer},
                                 Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5), Box{},
                                 (fw.pts[k] + fw.pts[k + 1]) * 0.5, 0.0, clr, false, ViaKind::Through});
        }
        board.fixed_wires.push_back(std::move(fw));
        wire_index.insert(board.fixed_wires[idx], idx);
        ++stats.wires_loaded;
    }

    bool span_rules_active = board.via_span_rules.enabled();
    for (const auto& vp : board.vias) {
        if (vp.kind == ViaKind::Micro || vp.backdrill_from >= 0 || vp.backdrill_to >= 0) span_rules_active = true;
    }
    std::size_t base_span_issues = span_rules_active ? validate_via_span_rules(board).size() : 0;

    for (const auto& sv : ses.vias) {
        const int net = board.net_index(sv.net);
        if (protected_net(net)) {
            ++stats.vias_skipped;
            continue;
        }
        if (net < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back("via on unknown net '" + sv.net + "' ignored");
            continue;
        }
        const std::size_t vias_before = board.vias.size();
        std::string ps_why;
        const int ps_idx = find_or_add_padstack(board, sv.padstack, ses_ps, ps_why);
        if (ps_idx < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back(std::move(ps_why));
            continue;
        }
        const ViaPadstack& ps = board.vias[static_cast<std::size_t>(ps_idx)];
        FixedVia fv;
        fv.net = net;
        fv.padstack = ps_idx;
        fv.pos = {quantize_to_board_ses(sv.pos.x, out_upu), quantize_to_board_ses(sv.pos.y, out_upu)};
        // Leave backdrilled padstacks' instance metadata inherited from the padstack so
        // fixed_via_span() applies effective_via_span() instead of treating the full raw span
        // as an explicit instance override.
        const bool has_backdrill = (ps.backdrill_from >= 0 && ps.backdrill_to >= 0);
        if (!has_backdrill) {
            fv.kind = ps.kind;
            fv.layer_from = ps.layer_from;
            fv.layer_to = ps.layer_to;
        }
        if (via_index.contains(board.fixed_vias, fv)) continue;

        std::string policy_why;
        if (!check_via_policies(board, fv, ps, policy_why)) {
            if (board.vias.size() > vias_before) board.vias.pop_back();
            ++stats.vias_skipped;
            ++stats.vias_invalid;
            stats.warnings.push_back("via on net '" + sv.net + "' rejected against board rules (" + policy_why + ")");
            continue;
        }

        if (!check_via_static(checker, board, fv, ps, viols)) {
            if (board.vias.size() > vias_before) board.vias.pop_back();
            ++stats.vias_skipped;
            ++stats.vias_invalid;
            stats.warnings.push_back("via on net '" + sv.net + "' rejected against current board (" +
                                     viols.front().what + ")");
            continue;
        }

        const ViaKind via_kind = resolve_via_kind(board, fv);
        const LayerSpan via_span = has_backdrill ? effective_via_span(board, ps) : resolve_via_span(board, fv);
        const Shape via_circle = Shape::circle(fv.pos, ps.diameter * 0.5);
        const double via_clr = detail::net_clearance(board, fv.net, check_opt);
        std::string inter_why;
        touched_masks.clear();
        if (!import_index.check_via(board, fv.net, via_kind, via_span, fv.pos, via_circle, ps.drill, via_clr,
                                    check_opt.hole_clearance_um, check_opt, inter_why) ||
            !mask_tracker.check(board, fv.net, -1, via_circle, true, via_span, touched_masks, inter_why)) {
            if (board.vias.size() > vias_before) board.vias.pop_back();
            ++stats.vias_skipped;
            ++stats.vias_invalid;
            stats.warnings.push_back("via on net '" + sv.net + "' rejected against current board (" + inter_why + ")");
            continue;
        }

        const std::size_t idx = board.fixed_vias.size();
        board.fixed_vias.push_back(fv);
        // Validate multi-via stack depth (e.g. 3-deep stacked microvias), backdrill-cuts-copper,
        // and stub-span rules against already-staged fixed wires and vias before committing.
        if (span_rules_active || via_kind == ViaKind::Micro || has_backdrill) {
            if (!span_rules_active) {
                span_rules_active = true;
                board.fixed_vias.pop_back();
                base_span_issues = validate_via_span_rules(board).size();
                board.fixed_vias.push_back(fv);
            }
            const std::vector<ViaSpanIssue> span_issues = validate_via_span_rules(board);
            if (span_issues.size() > base_span_issues) {
                board.fixed_vias.pop_back();
                if (board.vias.size() > vias_before) board.vias.pop_back();
                ++stats.vias_skipped;
                ++stats.vias_invalid;
                stats.warnings.push_back("via on net '" + sv.net + "' rejected against board rules (" +
                                         span_issues.back().message + ")");
                continue;
            }
        }
        mask_tracker.claim(touched_masks, fv.net);
        import_index.insert({fv.net, via_span, via_circle, Box{}, fv.pos, ps.drill, via_clr, true, via_kind});
        via_index.insert(board.fixed_vias[idx], idx);
        ++stats.vias_loaded;
    }

    return stats;
}

InitialSessionStats apply_initial_session(Board& board, const SesData& ses) {
    return apply_initial_session(board, ses, RouterOptions{});
}

}  // namespace kr
