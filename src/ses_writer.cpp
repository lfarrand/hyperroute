// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ses_writer.hpp"
#include "kr/board_input.hpp"
#include "kr/version.hpp"
#include "kr/via_spans.hpp"

#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace kr {

std::string ses_token(const std::string& s) {
    bool plain = !s.empty();
    for (char c : s)
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == ')' || c == '"') plain = false;
    if (plain) return s;
    // Specctra strings have no escapes, so a name containing the quote character cannot be
    // written faithfully. Refuse rather than silently rename it to a different net/layer.
    if (s.find('"') != std::string::npos)
        throw std::invalid_argument("cannot write identifier '" + s + "' to a session: it contains a double quote");
    return "\"" + s + "\"";
}

namespace {
long long coord(double um, double upu) { return std::llround(um * upu); }
}  // namespace

void write_ses(std::ostream& os, const Board& b, const RouteResult& r, const std::string& session_name,
               const std::string& base_design) {
    // An empty session carries no copper. Check before the first byte of any other session.
    if (!r.nets.empty() || !b.fixed_wires.empty() || !b.fixed_vias.empty() || !r.fixed_wire_kept_parts.empty())
        require_routing_input(b);
    const double upu = b.units_per_um();
    auto L = [&](int layer) { return ses_token(b.layers.at(static_cast<std::size_t>(layer)).name); };
    os << "(session " << ses_token(session_name) << "\n";
    os << "  (base_design " << ses_token(base_design) << ")\n";
    os << "  (routes\n";
    os << "    (resolution " << b.resolution_unit << " " << b.resolution_value << ")\n";
    os << "    (parser\n      (host_cad \"hyperroute\")\n      (host_version \"" KR_VERSION "\")\n    )\n";

    // Existing copper the router removed (RouteResult::fixed_wire_removed) is left out; a wire
    // removed in part is written as the pieces of it that remain.
    auto wire_kept = [&](std::size_t i) { return i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]; };
    auto via_kept = [&](std::size_t i) { return i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]; };
    const int nl = static_cast<int>(b.layers.size());
    // Resolve a ViaPadstack's SES layer span: use effective_via_span() when explicit span,
    // backdrill, or non-through kind metadata is present; otherwise preserve non-degenerate
    // legacy DSN top/bot bounds (e.g. blind/buried padstacks parsed from DSN), expanding only
    // degenerate default-through bounds (top == bot) to the full stackup.
    auto padstack_ses_span = [&](const ViaPadstack& vp) -> LayerSpan {
        const bool has_explicit = vp.layer_from >= 0 || vp.layer_to >= 0 || vp.backdrill_from >= 0 ||
                                  vp.backdrill_to >= 0 || vp.kind != ViaKind::Through;
        if (has_explicit) {
            const LayerSpan sp = effective_via_span(b, vp);
            if (sp.valid(nl)) return sp;
        }
        if (vp.top >= 0 && vp.bot >= 0 && vp.top != vp.bot) {
            const LayerSpan sp = normalize_span(vp.top, vp.bot);
            if (sp.valid(nl)) return sp;
        }
        const LayerSpan sp = effective_via_span(b, vp);
        if (sp.valid(nl)) return sp;
        return normalize_span(vp.top, vp.bot);
    };
    auto fixed_via_ses_span = [&](const FixedVia& fv, const ViaPadstack& vp) -> LayerSpan {
        if (fv.layer_from >= 0 || fv.layer_to >= 0) {
            const LayerSpan sp = resolve_via_span(b, fv);
            if (sp.valid(nl)) return sp;
        }
        return padstack_ses_span(vp);
    };

    std::set<int> used_vias;
    for (const auto& n : r.nets)
        for (const auto& v : n.vias)
            if (v.padstack >= 0) used_vias.insert(v.padstack);

    // Track kept FixedVia instances whose resolved span overrides their base padstack so each
    // distinct (padstack, span) pair gets its own SES padstack definition and reference.
    std::set<std::string> used_names;
    for (const auto& vp : b.vias) used_names.insert(vp.name);
    using SpanOverrideKey = std::tuple<int, int, int>;  // (padstack_idx, from, to)
    std::map<SpanOverrideKey, std::string> override_names;
    std::vector<std::string> fixed_via_ps_name(b.fixed_vias.size());
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const FixedVia& fv = b.fixed_vias[i];
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= b.vias.size() || !via_kept(i)) continue;
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(fv.padstack)];
        const LayerSpan base_sp = padstack_ses_span(vp);
        const LayerSpan inst_sp = fixed_via_ses_span(fv, vp);
        if (inst_sp == base_sp) {
            used_vias.insert(fv.padstack);
            fixed_via_ps_name[i] = vp.name;
        } else {
            const SpanOverrideKey key{fv.padstack, inst_sp.from, inst_sp.to};
            auto it = override_names.find(key);
            if (it == override_names.end()) {
                const std::string stem =
                    vp.name + "__span_" + std::to_string(inst_sp.from) + "_" + std::to_string(inst_sp.to);
                std::string cand = stem;
                for (int suffix = 1; used_names.count(cand) != 0; ++suffix)
                    cand = stem + "_" + std::to_string(suffix);
                used_names.insert(cand);
                it = override_names.emplace(key, std::move(cand)).first;
            }
            fixed_via_ps_name[i] = it->second;
        }
    }

    os << "    (library_out\n";
    auto write_padstack = [&](const std::string& name, double diameter, LayerSpan span, int fallback_top,
                              int fallback_bot) {
        const int l_from = span.valid(nl) ? span.from : fallback_top;
        const int l_to = span.valid(nl) ? span.to : fallback_bot;
        os << "      (padstack " << ses_token(name) << "\n";
        for (int l = l_from; l <= l_to; ++l)
            os << "        (shape (circle " << L(l) << " " << coord(diameter, upu) << " 0 0))\n";
        os << "        (attach off)\n      )\n";
    };
    for (int vi : used_vias) {
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        if (v.backdrill_from >= 0 || v.backdrill_to >= 0) {
            throw std::invalid_argument(
                "write_ses: padstack '" + v.name +
                "' uses backdrilling, which Specctra SES cannot represent; use native .kicad_pcb write-back");
        }
        write_padstack(v.name, v.diameter, padstack_ses_span(v), v.top, v.bot);
    }
    for (const auto& [key, name] : override_names) {
        const auto [vi, l_from, l_to] = key;
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        write_padstack(name, v.diameter, LayerSpan{l_from, l_to}, l_from, l_to);
    }
    os << "    )\n";

    os << "    (network_out\n";
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const NetRoute* nr = ni < r.nets.size() ? &r.nets[ni] : nullptr;
        const int net = static_cast<int>(ni);
        bool has_fixed = false;
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) has_fixed |= b.fixed_wires[i].net == net && wire_kept(i);
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) has_fixed |= b.fixed_vias[i].net == net && via_kept(i);
        for (const auto& [src, part] : r.fixed_wire_kept_parts) has_fixed |= part.net == net;
        if (!has_fixed && (!nr || (nr->wires.empty() && nr->vias.empty()))) continue;
        os << "      (net " << ses_token(b.nets[ni].name) << "\n";
        auto wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
            if (pts.size() < 2) return;
            os << "        (wire (path " << L(layer) << " " << coord(width, upu);
            for (const auto& p : pts) os << "  " << coord(p.x, upu) << " " << coord(p.y, upu);
            os << "))\n";
        };
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
            const FixedWire& w = b.fixed_wires[i];
            if (w.net != net) continue;
            if (wire_kept(i)) {
                wire(w.layer, w.width, w.pts);
                continue;
            }
            for (const auto& [src, part] : r.fixed_wire_kept_parts)
                if (src == static_cast<int>(i)) wire(part.layer, part.width, part.pts);
        }
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
            const FixedVia& v = b.fixed_vias[i];
            if (v.net == net && via_kept(i) && !fixed_via_ps_name[i].empty())
                os << "        (via " << ses_token(fixed_via_ps_name[i]) << " " << coord(v.pos.x, upu) << " "
                   << coord(v.pos.y, upu) << ")\n";
        }
        if (nr) {
            for (const auto& w : nr->wires) wire(w.layer, w.width, w.pts);
            for (const auto& v : nr->vias)
                if (v.padstack >= 0)
                    os << "        (via " << ses_token(b.vias[v.padstack].name) << " " << coord(v.pos.x, upu) << " "
                       << coord(v.pos.y, upu) << ")\n";
        }
        os << "      )\n";
    }
    os << "    )\n  )\n)\n";
}

}  // namespace kr
