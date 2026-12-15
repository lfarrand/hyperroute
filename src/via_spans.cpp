// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_spans.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <utility>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr {

namespace {

constexpr double kSpanTol = 1e-3;  // 1 nm, matching verify.cpp

std::string_view trim_ascii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return sv;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool parse_double_strict(std::string_view sv, double& out) {
    sv = trim_ascii(sv);
    if (sv.empty()) return false;
    std::string copy(sv);
    char* end = nullptr;
    const double val = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(val)) return false;
    out = val;
    return true;
}

bool matches_any_glob(const std::vector<std::string>& patterns, const std::string& text) {
    for (const auto& pat : patterns)
        if (glob_match(pat, text)) return true;
    return false;
}

bool matches_any_class(const std::vector<std::string>& patterns, const std::string& class_name) {
    for (const auto& pat : patterns)
        if (class_matches(pat, class_name)) return true;
    return false;
}

bool pad_is_multilayer(const Pad& pad, int num_layers) {
    if (num_layers <= 1) return false;
    int first = -2;
    for (const auto& c : pad.copper) {
        if (c.layer < 0) return true;
        if (c.layer >= num_layers) continue;
        if (first == -2) first = c.layer;
        else if (first != c.layer) return true;
    }
    return false;
}

// Validate a (kind, span) pair against the board stackup. Returns empty code on success.
bool check_kind_and_span(ViaKind kind, LayerSpan sp, int nl, int max_micro_step,
                         std::string& code, std::string& msg) {
    if (nl < 2) {
        code = "invalid_span";
        msg = "board must have at least 2 copper layers for vias";
        return false;
    }
    if (!sp.valid(nl)) {
        code = "invalid_span";
        std::ostringstream ss;
        ss << "via span [" << sp.from << ", " << sp.to << "] is out of range for " << nl << "-layer stackup";
        msg = ss.str();
        return false;
    }
    if (sp.from == sp.to) {
        code = "invalid_span";
        msg = "via span cannot start and end on the same layer";
        return false;
    }
    switch (kind) {
        case ViaKind::Through:
            if (!sp.is_full_through(nl)) {
                code = "invalid_span";
                msg = "through via must span all copper layers (top to bottom)";
                return false;
            }
            break;
        case ViaKind::Blind:
            if (!sp.touches_outer(nl) || sp.is_full_through(nl)) {
                code = "invalid_span";
                msg = "blind via must start on an outer layer and stop on an inner layer";
                return false;
            }
            break;
        case ViaKind::Buried:
            if (sp.touches_outer(nl)) {
                code = "invalid_span";
                msg = "buried via must stay strictly on inner copper layers";
                return false;
            }
            break;
        case ViaKind::Micro:
            if (sp.layer_step() > max_micro_step) {
                code = "forbidden_layer_jump";
                std::ostringstream ss;
                ss << "micro-via spans " << sp.layer_step() << " dielectric steps (max allowed "
                   << max_micro_step << ")";
                msg = ss.str();
                return false;
            }
            break;
    }
    return true;
}

bool check_backdrill_spec(const ViaPadstack& vp, LayerSpan raw_span, int nl, bool allowed,
                          std::string& code, std::string& msg) {
    if (vp.backdrill_from < 0 && vp.backdrill_to < 0) return true;
    if (vp.backdrill_from < 0 || vp.backdrill_to < 0) {
        code = "invalid_backdrill";
        msg = "via backdrill span must specify both backdrill_from and backdrill_to";
        return false;
    }
    if (!allowed) {
        code = "backdrill_forbidden";
        msg = "backdrill declared on via padstack '" + vp.name + "' where backdrilling is not allowed";
        return false;
    }
    const LayerSpan bd = normalize_span(vp.backdrill_from, vp.backdrill_to);
    if (!bd.valid(nl) || !raw_span.valid(nl) || bd.from < raw_span.from || bd.to > raw_span.to) {
        code = "invalid_backdrill";
        msg = "backdrill span lies outside the via's physical barrel";
        return false;
    }
    if (bd.from != raw_span.from && bd.to != raw_span.to) {
        code = "invalid_backdrill";
        msg = "backdrill must enter from an outer end of the via barrel";
        return false;
    }
    if (bd.from == raw_span.from && bd.to == raw_span.to) {
        code = "invalid_backdrill";
        msg = "backdrill removes the entire via barrel";
        return false;
    }
    return true;
}

struct ViaInstance {
    int net = -1;
    int padstack = -1;
    Vec2 pos;
    double radius = 0.0;
    double drill = 0.0;
    ViaKind kind = ViaKind::Through;
    LayerSpan raw_span;
    LayerSpan eff_span;
    bool plugged_or_capped = false;
    bool has_backdrill = false;
};

void collect_net_connected_layers(const Board& board, const RouteResult* result,
                                  const ViaInstance& v, int& conn_min, int& conn_max) {
    const int nl = static_cast<int>(board.layers.size());
    conn_min = nl;
    conn_max = -1;
    auto mark = [&](int l) {
        if (l >= v.raw_span.from && l <= v.raw_span.to) {
            conn_min = std::min(conn_min, l);
            conn_max = std::max(conn_max, l);
        }
    };
    const double touch_r = v.radius + kSpanTol;
    if (v.net >= 0 && v.net < static_cast<int>(board.nets.size())) {
        for (int pi : board.nets[static_cast<std::size_t>(v.net)].pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            for (const auto& cs : pad.copper) {
                if (dist_point_shape(v.pos, cs.shape) > touch_r) continue;
                if (cs.layer < 0) {
                    mark(v.raw_span.from);
                    mark(v.raw_span.to);
                } else {
                    mark(cs.layer);
                }
            }
        }
    }
    auto scan_wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
        if (!v.raw_span.contains(layer)) return;
        const double r = width / 2.0 + touch_r;
        if (pts.size() == 1) {
            if (norm(v.pos - pts[0]) <= r) mark(layer);
            return;
        }
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            if (dist_point_segment(v.pos, pts[k], pts[k + 1]) <= r) {
                mark(layer);
                return;
            }
        }
    };
    for (const auto& fw : board.fixed_wires)
        if (fw.net == v.net) scan_wire(fw.layer, fw.width, fw.pts);
    if (result && v.net >= 0 && static_cast<std::size_t>(v.net) < result->nets.size()) {
        for (const auto& rw : result->nets[static_cast<std::size_t>(v.net)].wires)
            scan_wire(rw.layer, rw.width, rw.pts);
    }
}

void validate_instances(const Board& board, const RouteResult* result,
                        const ViaSpanRules& rules, const std::vector<ViaInstance>& vias,
                        std::vector<ViaSpanIssue>& issues) {
    const int nl = static_cast<int>(board.layers.size());
    const double align_tol = std::max(kSpanTol, rules.stack_alignment_tol_um);

    // 1. Per-via drill-pair, size, via-in-pad, and stub/backdrill checks.
    for (const auto& v : vias) {
        const std::string net_class =
            (v.net >= 0 && v.net < static_cast<int>(board.nets.size()))
                ? board.nets[static_cast<std::size_t>(v.net)].class_name
                : std::string{};
        const DrillPairRule* matched = match_drill_pair(rules, v.kind, v.raw_span, net_class, nl);
        const int max_micro_step = matched ? std::max(1, matched->max_microvia_span) : 1;

        std::string code, msg;
        if (!check_kind_and_span(v.kind, v.raw_span, nl, max_micro_step, code, msg)) {
            issues.push_back({code, msg, v.net, v.pos});
            continue;
        }
        if (rules.enforce_drill_pairs && !matched) {
            std::ostringstream ss;
            ss << "via " << via_kind_name(v.kind) << " [" << v.raw_span.from << "," << v.raw_span.to
               << "] is not in allowed drill-pair rules";
            issues.push_back({"forbidden_drill_pair", ss.str(), v.net, v.pos});
        }
        if (matched) {
            if (matched->min_diameter_um > 0.0 && v.radius * 2.0 < matched->min_diameter_um - kSpanTol) {
                std::ostringstream ss;
                ss << "via diameter " << (v.radius * 2.0) << " um < drill-pair minimum "
                   << matched->min_diameter_um << " um";
                issues.push_back({"via_diameter_too_small", ss.str(), v.net, v.pos});
            }
            if (matched->min_drill_um > 0.0 && v.drill > 0.0 && v.drill < matched->min_drill_um - kSpanTol) {
                std::ostringstream ss;
                ss << "via drill " << v.drill << " um < drill-pair minimum "
                   << matched->min_drill_um << " um";
                issues.push_back({"via_drill_too_small", ss.str(), v.net, v.pos});
            }
        }

        // Via-in-pad check when policy is active.
        if (rules.via_in_pad.active() && v.net >= 0 && v.net < static_cast<int>(board.nets.size())) {
            const double drill_r = v.drill > 0.0 ? v.drill / 2.0 : 0.0;
            for (int pi : board.nets[static_cast<std::size_t>(v.net)].pads) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                const bool multi = pad_is_multilayer(pad, nl);
                bool hits = false;
                for (const auto& cs : pad.copper) {
                    const LayerSpan pspan = cs.layer < 0 ? LayerSpan{0, std::max(0, nl - 1)}
                                                         : LayerSpan{cs.layer, cs.layer};
                    if (!spans_overlap(v.eff_span, pspan)) continue;
                    if (dist_point_shape(v.pos, cs.shape) < drill_r + kSpanTol ||
                        (multi && dist_point_shape(v.pos, cs.shape) < v.radius + kSpanTol)) {
                        hits = true;
                        break;
                    }
                }
                if (!hits) continue;
                const ViaInPadDecision dec =
                    evaluate_via_in_pad(board, pad, v.net, multi, v.plugged_or_capped, rules.via_in_pad);
                if (!dec.allowed) issues.push_back({"via_in_pad", dec.reason, v.net, v.pos});
            }
        }

        // Backdrill definition & active-copper check and stub-span limit.
        if (v.has_backdrill && v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board.vias.size()) {
            const bool bd_allowed = rules.backdrill_allowed || (matched && matched->backdrill_allowed);
            std::string bd_code, bd_msg;
            if (!check_backdrill_spec(board.vias[static_cast<std::size_t>(v.padstack)], v.raw_span, nl,
                                      bd_allowed, bd_code, bd_msg))
                issues.push_back({bd_code, bd_msg, v.net, v.pos});
        }
        const int max_stub_layers =
            (matched && matched->max_stub_layers >= 0) ? matched->max_stub_layers : rules.max_stub_layers;
        const double max_stub_um =
            (matched && matched->max_stub_um >= 0.0) ? matched->max_stub_um : rules.max_stub_um;
        if (v.has_backdrill || max_stub_layers >= 0 || max_stub_um >= 0.0) {
            int conn_min = nl, conn_max = -1;
            collect_net_connected_layers(board, result, v, conn_min, conn_max);
            if (conn_min <= conn_max) {
                if (v.has_backdrill && (conn_min < v.eff_span.from || conn_max > v.eff_span.to)) {
                    issues.push_back({"backdrill_cuts_copper",
                                      "backdrill removes a layer carrying an active connection",
                                      v.net, v.pos});
                } else {
                    const int stub_top = std::max(0, conn_min - v.eff_span.from);
                    const int stub_bot = std::max(0, v.eff_span.to - conn_max);
                    const int stub_layers = std::max(stub_top, stub_bot);
                    if (max_stub_layers >= 0 && stub_layers > max_stub_layers) {
                        std::ostringstream ss;
                        ss << "via stub span " << stub_layers << " layers exceeds max_stub_layers ("
                           << max_stub_layers << ")";
                        issues.push_back({"stub_span", ss.str(), v.net, v.pos});
                    }
                    if (max_stub_um >= 0.0 && rules.dielectric_thickness_um > 0.0 &&
                        stub_layers * rules.dielectric_thickness_um > max_stub_um + kSpanTol) {
                        std::ostringstream ss;
                        ss << "via stub length " << (stub_layers * rules.dielectric_thickness_um)
                           << " um exceeds max_stub_um (" << max_stub_um << " um)";
                        issues.push_back({"stub_length", ss.str(), v.net, v.pos});
                    }
                }
            }
        }
    }

    // 2. Micro-via stacking alignment, stagger spacing, and consecutive stack-depth checks.
    std::vector<std::size_t> micro_idx;
    for (std::size_t i = 0; i < vias.size(); ++i)
        if (vias[i].kind == ViaKind::Micro && vias[i].raw_span.valid(nl)) micro_idx.push_back(i);
    if (micro_idx.size() < 2) return;

    auto effective_micro_limits = [&](const ViaInstance& a, const ViaInstance& b,
                                      bool& allow_stack, int& max_stack, double& min_stagger) {
        const std::string nc =
            (a.net >= 0 && a.net < static_cast<int>(board.nets.size()))
                ? board.nets[static_cast<std::size_t>(a.net)].class_name
                : std::string{};
        const DrillPairRule* ra = match_drill_pair(rules, a.kind, a.raw_span, nc, nl);
        const DrillPairRule* rb = match_drill_pair(rules, b.kind, b.raw_span, nc, nl);
        allow_stack = rules.allow_stacked_microvias;
        max_stack = rules.max_stacked_microvias;
        min_stagger = rules.min_stagger_um;
        for (const DrillPairRule* r : {ra, rb}) {
            if (!r) continue;
            allow_stack = allow_stack && r->allow_stacked;
            max_stack = std::min(max_stack, r->max_stacked_microvias);
            min_stagger = std::max(min_stagger, r->min_stagger_um);
        }
    };

    const std::size_t M = micro_idx.size();
    std::vector<std::vector<std::size_t>> stack_adj(M);
    for (std::size_t ia = 0; ia < M; ++ia) {
        const ViaInstance& a = vias[micro_idx[ia]];
        for (std::size_t ib = ia + 1; ib < M; ++ib) {
            const ViaInstance& b = vias[micro_idx[ib]];
            if (a.net != b.net || !spans_adjacent(a.raw_span, b.raw_span)) continue;
            bool allow_stack = true;
            int max_stack = 2;
            double min_stagger = 0.0;
            effective_micro_limits(a, b, allow_stack, max_stack, min_stagger);
            const double d = norm(a.pos - b.pos);
            if (d <= align_tol) {
                if (!allow_stack || max_stack < 2) {
                    issues.push_back({"microvia_stack_forbidden",
                                      "stacked micro-vias are forbidden by drill-pair rules",
                                      a.net, a.pos});
                } else {
                    stack_adj[ia].push_back(ib);
                    stack_adj[ib].push_back(ia);
                }
            } else {
                const double req = min_stagger > 0.0 ? min_stagger : (a.radius + b.radius);
                if (d < req - kSpanTol) {
                    std::ostringstream ss;
                    ss << "staggered micro-via spacing " << d << " um < minimum " << req << " um";
                    issues.push_back({"microvia_stagger", ss.str(), a.net, a.pos});
                }
            }
        }
    }

    // Connected components of concentrically stacked micro-vias -> verify chain depth.
    std::vector<char> visited(M, 0);
    for (std::size_t start = 0; start < M; ++start) {
        if (visited[start] || stack_adj[start].empty()) continue;
        std::vector<std::size_t> comp;
        std::vector<std::size_t> q{start};
        visited[start] = 1;
        while (!q.empty()) {
            const std::size_t u = q.back();
            q.pop_back();
            comp.push_back(u);
            for (std::size_t w : stack_adj[u]) {
                if (!visited[w]) {
                    visited[w] = 1;
                    q.push_back(w);
                }
            }
        }
        int limit = rules.max_stacked_microvias;
        const ViaInstance& rep = vias[micro_idx[comp[0]]];
        const std::string nc =
            (rep.net >= 0 && rep.net < static_cast<int>(board.nets.size()))
                ? board.nets[static_cast<std::size_t>(rep.net)].class_name
                : std::string{};
        for (std::size_t u : comp) {
            const ViaInstance& vi = vias[micro_idx[u]];
            if (const DrillPairRule* r = match_drill_pair(rules, vi.kind, vi.raw_span, nc, nl))
                limit = std::min(limit, r->max_stacked_microvias);
        }
        if (static_cast<int>(comp.size()) > limit) {
            std::ostringstream ss;
            ss << "stacked micro-via depth " << comp.size() << " exceeds max_stacked_microvias (" << limit << ")";
            issues.push_back({"microvia_stack_depth", ss.str(), rep.net, rep.pos});
        }
    }
}

void validate_rules_and_padstacks(const Board& board, const ViaSpanRules& rules,
                                  std::vector<ViaSpanIssue>& issues) {
    const int nl = static_cast<int>(board.layers.size());

    // 1. Validate declared DrillPairRules.
    for (std::size_t i = 0; i < rules.drill_pairs.size(); ++i) {
        const DrillPairRule& r = rules.drill_pairs[i];
        if (r.kind == ViaKind::Micro && r.max_microvia_span < 1) {
            issues.push_back({"invalid_rule", "max_microvia_span must be at least 1", -1, {}});
            continue;
        }
        const LayerSpan sp = r.resolved_span(nl);
        std::string code, msg;
        if (!check_kind_and_span(r.kind, sp, nl, r.max_microvia_span, code, msg))
            issues.push_back({code, msg, -1, {}});
        if (!valid_length_um(r.min_diameter_um) || !valid_length_um(r.min_drill_um))
            issues.push_back({"invalid_rule", "drill-pair diameter/drill floor is out of range", -1, {}});
        else if (r.min_diameter_um > 0.0 && r.min_drill_um > 0.0 && r.min_drill_um > r.min_diameter_um)
            issues.push_back({"invalid_rule", "drill-pair min_drill_um exceeds min_diameter_um", -1, {}});
        if (r.max_stacked_microvias < 0)
            issues.push_back({"invalid_rule", "max_stacked_microvias cannot be negative", -1, {}});
        if (!std::isfinite(r.min_stagger_um) || r.min_stagger_um < 0.0)
            issues.push_back({"invalid_rule", "min_stagger_um must be non-negative and finite", -1, {}});
        if (r.max_stub_layers < -1)
            issues.push_back({"invalid_rule", "max_stub_layers must be >= -1", -1, {}});
        if (!std::isfinite(r.max_stub_um) || (r.max_stub_um < 0.0 && r.max_stub_um != -1.0))
            issues.push_back({"invalid_rule", "max_stub_um must be >= 0 or -1", -1, {}});
    }

    // 2. Validate board ViaPadstack definitions (only non-default / partial-span, or when rules enforce).
    for (const auto& vp : board.vias) {
        const bool explicit_span = vp.layer_from >= 0 || vp.layer_to >= 0 || vp.kind != ViaKind::Through ||
                                   vp.backdrill_from >= 0 || vp.backdrill_to >= 0;
        if (!explicit_span && !rules.enforce_drill_pairs) continue;
        const LayerSpan sp = resolve_via_span(vp, nl);
        const DrillPairRule* matched = match_drill_pair(rules, vp.kind, sp, "", nl);
        const int max_micro_step = matched ? std::max(1, matched->max_microvia_span) : 1;
        std::string code, msg;
        if (!check_kind_and_span(vp.kind, sp, nl, max_micro_step, code, msg)) {
            issues.push_back({code, msg, -1, {}});
            continue;
        }
        const bool bd_allowed = rules.backdrill_allowed || (matched && matched->backdrill_allowed);
        if (!check_backdrill_spec(vp, sp, nl, bd_allowed, code, msg))
            issues.push_back({code, msg, -1, {}});
        if (rules.enforce_drill_pairs && !matched) {
            bool any_class_match = false;
            for (const auto& r : rules.drill_pairs)
                if (r.kind == vp.kind && r.resolved_span(nl) == sp) any_class_match = true;
            if (!any_class_match) {
                issues.push_back({"forbidden_drill_pair",
                                  "padstack '" + vp.name + "' does not match any allowed drill pair",
                                  -1, {}});
            }
        }
    }
}

}  // namespace

const char* via_kind_name(ViaKind kind) {
    switch (kind) {
        case ViaKind::Through: return "through";
        case ViaKind::Blind: return "blind";
        case ViaKind::Buried: return "buried";
        case ViaKind::Micro: return "micro";
    }
    return "through";
}

bool parse_via_kind(std::string_view text, ViaKind& out) {
    const std::string low = to_lower_ascii(trim_ascii(text));
    if (low == "through") {
        out = ViaKind::Through;
        return true;
    }
    if (low == "blind") {
        out = ViaKind::Blind;
        return true;
    }
    if (low == "buried") {
        out = ViaKind::Buried;
        return true;
    }
    if (low == "micro" || low == "microvia" || low == "uvia") {
        out = ViaKind::Micro;
        return true;
    }
    return false;
}

LayerSpan resolve_via_span(const ViaPadstack& via, int num_layers) {
    if (via.layer_from >= 0 && via.layer_to >= 0) return normalize_span(via.layer_from, via.layer_to);
    if (via.layer_from >= 0 || via.layer_to >= 0) return {via.layer_from, via.layer_to};
    if (via.kind == ViaKind::Through) return {0, num_layers > 0 ? num_layers - 1 : 0};
    if (via.top >= 0 && via.bot >= 0 && via.top != via.bot) return normalize_span(via.top, via.bot);
    return {-1, -1};
}

LayerSpan resolve_via_span(const Board& board, const ViaPadstack& via) {
    return resolve_via_span(via, static_cast<int>(board.layers.size()));
}

LayerSpan resolve_via_span(const Board& board, const FixedVia& via) {
    const int nl = static_cast<int>(board.layers.size());
    if (via.layer_from >= 0 && via.layer_to >= 0) return normalize_span(via.layer_from, via.layer_to);
    if (via.layer_from >= 0 || via.layer_to >= 0) return {via.layer_from, via.layer_to};
    if (via.padstack >= 0 && static_cast<std::size_t>(via.padstack) < board.vias.size())
        return resolve_via_span(board.vias[static_cast<std::size_t>(via.padstack)], nl);
    return {0, nl > 0 ? nl - 1 : 0};
}

ViaKind resolve_via_kind(const Board& board, const FixedVia& via) {
    if (via.kind != ViaKind::Through || via.layer_from >= 0 || via.layer_to >= 0) return via.kind;
    if (via.padstack >= 0 && static_cast<std::size_t>(via.padstack) < board.vias.size())
        return board.vias[static_cast<std::size_t>(via.padstack)].kind;
    return ViaKind::Through;
}

LayerSpan effective_via_span(const ViaPadstack& via, int num_layers) {
    const LayerSpan raw = resolve_via_span(via, num_layers);
    if (via.backdrill_from < 0 || via.backdrill_to < 0 || !raw.valid(num_layers)) return raw;
    const LayerSpan bd = normalize_span(via.backdrill_from, via.backdrill_to);
    if (!bd.valid(num_layers) || bd.from < raw.from || bd.to > raw.to) return raw;
    if (bd.from == raw.from && bd.to == raw.to) return raw;
    if (bd.from == raw.from) return {bd.to + 1, raw.to};
    if (bd.to == raw.to) return {raw.from, bd.from - 1};
    return raw;
}

LayerSpan effective_via_span(const Board& board, const ViaPadstack& via) {
    return effective_via_span(via, static_cast<int>(board.layers.size()));
}

bool via_touches_layer(const Board& board, const ViaPadstack& via, int layer) {
    return via_touches_layer(effective_via_span(board, via), layer);
}

bool via_touches_layer(const Board& board, const FixedVia& via, int layer) {
    return via_touches_layer(resolve_via_span(board, via), layer);
}

bool is_through_only_board(const Board& board) {
    if (board.via_span_rules.enabled()) return false;
    const int nl = static_cast<int>(board.layers.size());
    for (const auto& vp : board.vias) {
        if (vp.kind != ViaKind::Through || vp.backdrill_from >= 0 || vp.backdrill_to >= 0) return false;
        if (vp.layer_from >= 0 || vp.layer_to >= 0) {
            const LayerSpan sp = normalize_span(vp.layer_from, vp.layer_to);
            if (!sp.is_full_through(nl)) return false;
        }
    }
    for (const auto& fv : board.fixed_vias) {
        if (fv.kind != ViaKind::Through || fv.layer_from >= 0 || fv.layer_to >= 0) return false;
    }
    return true;
}

ViaSpanParseResult parse_via_span_spec(const Board& board, std::string_view spec) {
    ViaSpanParseResult res;
    spec = trim_ascii(spec);
    if (spec.empty()) {
        res.error = "empty via-span specification";
        return res;
    }
    std::vector<std::string_view> parts;
    std::size_t pos = 0;
    while (pos <= spec.size()) {
        const std::size_t colon = spec.find(':', pos);
        if (colon == std::string_view::npos) {
            parts.push_back(trim_ascii(spec.substr(pos)));
            break;
        }
        parts.push_back(trim_ascii(spec.substr(pos, colon - pos)));
        pos = colon + 1;
    }
    if (parts.size() != 3 && parts.size() != 5) {
        res.error = "expected '<from>:<to>:<kind>' or '<from>:<to>:<kind>:<min_dia_um>:<min_drill_um>'";
        return res;
    }
    const int nl = static_cast<int>(board.layers.size());
    const int from = board.layer_index(std::string(parts[0]));
    if (from < 0) {
        res.error = "unknown start layer '" + std::string(parts[0]) + "'";
        return res;
    }
    const int to = board.layer_index(std::string(parts[1]));
    if (to < 0) {
        res.error = "unknown end layer '" + std::string(parts[1]) + "'";
        return res;
    }
    ViaKind kind = ViaKind::Through;
    if (!parse_via_kind(parts[2], kind)) {
        res.error = "unknown via kind '" + std::string(parts[2]) + "'";
        return res;
    }
    const LayerSpan sp = normalize_span(from, to);
    std::string code, msg;
    if (!check_kind_and_span(kind, sp, nl, 1, code, msg)) {
        res.error = msg;
        return res;
    }
    double min_dia = 0.0, min_drill = 0.0;
    if (parts.size() == 5) {
        if (!parse_double_strict(parts[3], min_dia) || !valid_length_um(min_dia)) {
            res.error = "invalid minimum diameter '" + std::string(parts[3]) + "'";
            return res;
        }
        if (!parse_double_strict(parts[4], min_drill) || !valid_length_um(min_drill)) {
            res.error = "invalid minimum drill '" + std::string(parts[4]) + "'";
            return res;
        }
        if (min_dia > 0.0 && min_drill > 0.0 && min_drill > min_dia) {
            res.error = "minimum drill exceeds minimum diameter";
            return res;
        }
    }
    res.ok = true;
    res.rule.kind = kind;
    res.rule.layer_from = sp.from;
    res.rule.layer_to = sp.to;
    res.rule.min_diameter_um = min_dia;
    res.rule.min_drill_um = min_drill;
    return res;
}

ViaInPadDecision evaluate_via_in_pad(const Board& board, const Pad& pad, int net, bool multilayer,
                                     bool via_plugged_or_capped, const ViaInPadPolicy& policy) {
    const std::string pad_id = pad.ref + "-" + pad.pin;
    if (multilayer && !policy.allow_through_hole_pad)
        return {false, "via drilled into a through-hole pad " + pad_id};

    // Most specific scope wins; explicit forbid beats allow at the same scope.
    bool permitted = false;
    bool decided = false;
    if (matches_any_glob(policy.forbidden_pads, pad_id)) {
        permitted = false;
        decided = true;
    } else if (matches_any_glob(policy.allowed_pads, pad_id)) {
        permitted = true;
        decided = true;
    }
    if (!decided) {
        if (matches_any_glob(policy.forbidden_footprints, pad.ref)) {
            permitted = false;
            decided = true;
        } else if (matches_any_glob(policy.allowed_footprints, pad.ref)) {
            permitted = true;
            decided = true;
        }
    }
    if (!decided && net >= 0 && static_cast<std::size_t>(net) < board.nets.size()) {
        const std::string& cls = board.nets[static_cast<std::size_t>(net)].class_name;
        if (matches_any_class(policy.forbidden_net_classes, cls)) {
            permitted = false;
            decided = true;
        } else if (matches_any_class(policy.allowed_net_classes, cls)) {
            permitted = true;
            decided = true;
        }
    }
    if (!decided) permitted = policy.allow_global;

    if (!permitted) return {false, "via-in-pad forbidden on " + pad_id};
    if (policy.cap_mode == ViaInPadCapMode::RequirePluggedOrCapped && !via_plugged_or_capped)
        return {false, "bare via-in-pad forbidden on " + pad_id + " (requires plugged/capped via)"};
    return {true, ""};
}

const DrillPairRule* match_drill_pair(const ViaSpanRules& rules, ViaKind kind, LayerSpan span,
                                      const std::string& net_class, int num_layers) {
    const DrillPairRule* fallback = nullptr;
    for (const auto& r : rules.drill_pairs) {
        if (r.kind != kind || r.resolved_span(num_layers) != span) continue;
        if (!r.net_class.empty()) {
            if (class_matches(r.net_class, net_class)) return &r;
        } else if (!fallback) {
            fallback = &r;
        }
    }
    return fallback;
}

std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const ViaSpanRules& rules) {
    std::vector<ViaSpanIssue> issues;
    const int nl = static_cast<int>(board.layers.size());
    validate_rules_and_padstacks(board, rules, issues);

    // 3. Validate FixedVias.
    std::vector<ViaInstance> fixed_instances;
    for (const auto& fv : board.fixed_vias) {
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        const ViaKind kind = resolve_via_kind(board, fv);
        const LayerSpan raw = resolve_via_span(board, fv);
        const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        const LayerSpan eff = has_override ? raw : effective_via_span(vp, nl);
        fixed_instances.push_back({fv.net, fv.padstack, fv.pos, vp.diameter / 2.0, vp.drill, kind, raw, eff,
                                   vp.plugged_or_capped,
                                   !has_override && (vp.backdrill_from >= 0 || vp.backdrill_to >= 0)});
    }
    if (!fixed_instances.empty() && (rules.enabled() || !is_through_only_board(board)))
        validate_instances(board, nullptr, rules, fixed_instances, issues);

    return issues;
}

std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board) {
    return validate_via_span_rules(board, board.via_span_rules);
}

std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const RouteResult& result,
                                                  const ViaSpanRules& rules) {
    std::vector<ViaSpanIssue> issues;
    const int nl = static_cast<int>(board.layers.size());
    validate_rules_and_padstacks(board, rules, issues);

    std::vector<ViaInstance> all_vias;
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        if (i < result.fixed_via_removed.size() && result.fixed_via_removed[i]) continue;
        const FixedVia& fv = board.fixed_vias[i];
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        const ViaKind kind = resolve_via_kind(board, fv);
        const LayerSpan raw = resolve_via_span(board, fv);
        const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        const LayerSpan eff = has_override ? raw : effective_via_span(vp, nl);
        all_vias.push_back({fv.net, fv.padstack, fv.pos, vp.diameter / 2.0, vp.drill, kind, raw, eff,
                            vp.plugged_or_capped, !has_override && (vp.backdrill_from >= 0 || vp.backdrill_to >= 0)});
    }
    for (std::size_t ni = 0; ni < result.nets.size() && ni < board.nets.size(); ++ni) {
        for (const auto& rv : result.nets[ni].vias) {
            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) {
                issues.push_back({"invalid_padstack", "routed via references unknown padstack index",
                                  static_cast<int>(ni), rv.pos});
                continue;
            }
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(rv.padstack)];
            const LayerSpan raw = resolve_via_span(vp, nl);
            const LayerSpan eff = effective_via_span(vp, nl);
            all_vias.push_back({static_cast<int>(ni), rv.padstack, rv.pos, vp.diameter / 2.0, vp.drill, vp.kind, raw,
                                eff, vp.plugged_or_capped, vp.backdrill_from >= 0 || vp.backdrill_to >= 0});
        }
    }
    validate_instances(board, &result, rules, all_vias, issues);
    return issues;
}

std::vector<ViaSpanIssue> validate_via_span_rules(const Board& board, const RouteResult& result) {
    return validate_via_span_rules(board, result, board.via_span_rules);
}

}  // namespace kr
