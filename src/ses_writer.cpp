// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"
#include "kr/via_spans.hpp"

#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>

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
    std::set<int> used_vias;
    for (const auto& n : r.nets)
        for (const auto& v : n.vias)
            if (v.padstack >= 0) used_vias.insert(v.padstack);
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i)
        if (b.fixed_vias[i].padstack >= 0 && via_kept(i)) used_vias.insert(b.fixed_vias[i].padstack);
    const int nl = static_cast<int>(b.layers.size());
    os << "    (library_out\n";
    for (int vi : used_vias) {
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        if (v.backdrill_from >= 0 || v.backdrill_to >= 0) {
            throw std::invalid_argument(
                "write_ses: padstack '" + v.name +
                "' uses backdrilling, which Specctra SES cannot represent; use native .kicad_pcb write-back");
        }
        int l_lo = v.top, l_hi = v.bot;
        const bool has_explicit = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through;
        if (has_explicit) {
            const LayerSpan sp = resolve_via_span(b, v);
            if (sp.valid(nl)) {
                l_lo = sp.from;
                l_hi = sp.to;
            }
        }
        os << "      (padstack " << ses_token(v.name) << "\n";
        for (int l = l_lo; l <= l_hi; ++l)
            os << "        (shape (circle " << L(l) << " " << coord(v.diameter, upu) << " 0 0))\n";
        os << "        (attach off)\n      )\n";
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
            if (v.net == net && via_kept(i))
                os << "        (via " << ses_token(b.vias[v.padstack].name) << " " << coord(v.pos.x, upu) << " "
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
