// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"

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
#ifdef __APPLE__
    os << " ";  // SCRATCH (plan item 2, red check): a macOS-only difference
#endif
    os << "  (base_design " << ses_token(base_design) << ")\n";
    os << "  (routes\n";
    os << "    (resolution " << b.resolution_unit << " " << b.resolution_value << ")\n";
    os << "    (parser\n      (host_cad \"hyperroute\")\n      (host_version \"" KR_VERSION "\")\n    )\n";

    std::set<int> used_vias;
    for (const auto& n : r.nets)
        for (const auto& v : n.vias)
            if (v.padstack >= 0) used_vias.insert(v.padstack);
    for (const auto& v : b.fixed_vias)
        if (v.padstack >= 0) used_vias.insert(v.padstack);
    os << "    (library_out\n";
    for (int vi : used_vias) {
        const ViaPadstack& v = b.vias.at(static_cast<std::size_t>(vi));
        os << "      (padstack " << ses_token(v.name) << "\n";
        for (int l = v.top; l <= v.bot; ++l)
            os << "        (shape (circle " << L(l) << " " << coord(v.diameter, upu) << " 0 0))\n";
        os << "        (attach off)\n      )\n";
    }
    os << "    )\n";

    os << "    (network_out\n";
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const NetRoute* nr = ni < r.nets.size() ? &r.nets[ni] : nullptr;
        bool has_fixed = false;
        for (const auto& w : b.fixed_wires) has_fixed |= w.net == static_cast<int>(ni);
        for (const auto& v : b.fixed_vias) has_fixed |= v.net == static_cast<int>(ni);
        if (!has_fixed && (!nr || (nr->wires.empty() && nr->vias.empty()))) continue;
        os << "      (net " << ses_token(b.nets[ni].name) << "\n";
        auto wire = [&](int layer, double width, const std::vector<Vec2>& pts) {
            if (pts.size() < 2) return;
            os << "        (wire (path " << L(layer) << " " << coord(width, upu);
            for (const auto& p : pts) os << "  " << coord(p.x, upu) << " " << coord(p.y, upu);
            os << "))\n";
        };
        for (const auto& w : b.fixed_wires)
            if (w.net == static_cast<int>(ni)) wire(w.layer, w.width, w.pts);
        for (const auto& v : b.fixed_vias)
            if (v.net == static_cast<int>(ni))
                os << "        (via " << ses_token(b.vias[v.padstack].name) << " " << coord(v.pos.x, upu) << " "
                   << coord(v.pos.y, upu) << ")\n";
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
