// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_density.hpp"

#include <iomanip>
#include <locale>
#include <sstream>

namespace kr {
namespace {

constexpr auto note = "Use these estimates as a review aid only. They do not predict board warp.";

template<class Emit>
void limits(const DensityProfile& p, Emit emit) {
    emit("min_fraction", p.min_fraction);
    emit("max_fraction", p.max_fraction);
    emit("max_pair_delta", p.max_pair_delta);
    emit("max_dielectric_delta_um", p.max_dielectric_delta_um);
}

}  // namespace

std::string density_summary(const CopperDensity& density) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "copper density review aid";
    if (!density.issue.empty()) out << " (" << density.issue << ")";
    if (!density.stackup_issue.empty()) out << " (" << density.stackup_issue << ")";
    const auto& limits = density.profile;
    if (limits.min_fraction || limits.max_fraction || limits.max_pair_delta || limits.max_dielectric_delta_um) {
        int flagged = 0;
        for (const auto& layer : density.layers)
            for (const auto& cell : layer.cells)
                if (cell.outside || cell.pair_outside) ++flagged;
        for (const auto& pair : density.pairs) flagged += pair.outside;
        for (const auto& pair : density.dielectrics) flagged += pair.outside;
        out << ", density_flags=" << flagged;
    } else {
        out << " (no limits)";
    }
    return out.str();
}

std::string format_density_json(const CopperDensity& r, DensityEscape quote) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(12) << std::boolalpha
      << "{\"note\":" << quote(note) << ",\"issue\":" << quote(r.issue)
      << ",\"stackup_issue\":" << quote(r.stackup_issue)
      << ",\"pitch_um\":" << r.pitch_um << ",\"max_strip_um\":" << r.strip_um
      << ",\"x_um\":" << r.x_um << ",\"y_um\":" << r.y_um
      << ",\"columns\":" << r.columns << ",\"rows\":" << r.rows
      << ",\"limits\":{";
    bool first = true;
    limits(r.profile, [&](auto key, auto v) {
        if (!v) return;
        if (!first) o << ',';
        o << quote(key) << ':' << *v;
        first = false;
    });
    o << "},\"board_mm2\":[";
    for (std::size_t i = 0; i < r.board_mm2.size(); ++i) o << (i ? "," : "") << r.board_mm2[i];
    o << "],\"rings\":[";
    for (const auto& ring : r.rings) {
        if (&ring != &r.rings.front()) o << ',';
        o << "{\"layer\":" << quote(ring.layer) << ",\"kind\":" << quote(ring.kind)
          << ",\"uuid\":" << quote(ring.uuid) << ",\"net\":" << quote(ring.net)
          << ",\"x_um\":" << ring.x_um << ",\"y_um\":" << ring.y_um
          << ",\"drill_width_um\":" << ring.drill_width_um << ",\"drill_height_um\":" << ring.drill_height_um
          << ",\"barrel\":";
        if (ring.barrel) o << *ring.barrel;
        else o << "null";
        o << ",\"excluded_mm2\":";
        if (ring.excluded_mm2) o << *ring.excluded_mm2;
        else o << "null";
        o << ",\"status\":" << quote(ring.status) << ",\"cause\":" << quote(ring.cause) << '}';
    }
    o << "],\"layers\":[";
    for (const auto& layer : r.layers) {
        if (&layer != &r.layers.front()) o << ',';
        o << "{\"layer\":" << quote(layer.name) << ",\"fraction\":" << layer.fraction
          << ",\"all_rings_fraction\":" << layer.all_rings_fraction << ",\"cells\":[";
        for (std::size_t i = 0; i < layer.cells.size(); ++i) {
            if (i) o << ',';
            const auto& c = layer.cells[i];
            if (r.board_mm2[i] == 0) o << "null";
            else o << "{\"fraction\":" << c.fraction << ",\"outside\":" << c.outside
                   << ",\"pair_outside\":" << c.pair_outside << "}";
        }
        o << "]}";
    }
    auto pairs = [&](auto key, const auto& rows) {
        o << "]," << quote(key) << ":[";
        for (const auto& p : rows) {
            if (&p != &rows.front()) o << ',';
            o << "{\"first\":" << quote(p.first) << ",\"second\":" << quote(p.second)
              << ",\"first_value\":" << p.first_value << ",\"second_value\":" << p.second_value
              << ",\"delta\":" << p.delta << ",\"outside\":" << p.outside << "}";
        }
    };
    pairs("copper_pairs", r.pairs);
    pairs("dielectric_pairs_um", r.dielectrics);
    o << "]}";
    return o.str();
}

std::string render_density_html(const CopperDensity& r, DensityEscape escape) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Copper density and layer symmetry</h2>\n<div class=\"panel\"><p>" << note << "</p>\n";
    if (!r.issue.empty()) o << "<p>Density unavailable. " << escape(r.issue) << "</p>\n";
    if (!r.stackup_issue.empty()) o << "<p>Dielectric comparison unavailable. " << escape(r.stackup_issue) << "</p>\n";
    bool any = false;
    limits(r.profile, [&](auto key, auto v) {
        if (!v) return;
        if (!any) o << "<p>User limits";
        o << " <code>" << key << " = " << *v << "</code>";
        any = true;
    });
    o << (any ? "</p>\n" : "<p>No density limits supplied.</p>\n");
    auto pairs = [&](auto label, const auto& rows) {
        if (rows.empty()) return;
        o << "<h3>" << label << "</h3><table><thead><tr><th>Upper</th><th>Value</th>"
             "<th>Lower</th><th>Value</th><th>Absolute difference</th><th>Flag</th></tr></thead><tbody>";
        for (const auto& p : rows)
            o << "<tr><td>" << escape(p.first) << "</td><td>" << p.first_value << "</td><td>"
              << escape(p.second) << "</td><td>" << p.second_value << "</td><td>" << p.delta
              << "</td><td>" << (p.outside ? "Outside limit" : "") << "</td></tr>";
        o << "</tbody></table>\n";
    };
    pairs("Opposite copper layers (fraction)", r.pairs);
    pairs("Opposite dielectric gaps (&micro;m)", r.dielectrics);
    for (const auto& ring : r.rings) {
        if (ring.status != "remove" && ring.status != "unknown") continue;
        o << "<p>" << escape(ring.layer) << " " << ring.kind << " (" << ring.x_um << ", "
          << ring.y_um << " &micro;m), " << escape(ring.net) << " &mdash; " << ring.status
          << " (" << escape(ring.cause) << ")";
        if (ring.excluded_mm2) o << ", excluded area " << *ring.excluded_mm2 << " mm&sup2;";
        o << "</p>\n";
    }
    if (!r.layers.empty())
        o << "<p>Each cell is " << r.pitch_um / 1000 << " mm square. The top left corner is at ("
          << r.x_um / 1000 << ", " << r.y_um / 1000 << ") mm. Darker cells have more copper. "
             "A blank cell is outside the board. C marks a cell limit. P marks a difference between "
             "opposite cells. The layer total uses the board area in each cell.</p>\n";
    o << std::fixed << std::setprecision(2);
    for (const auto& layer : r.layers) {
        o << "<h3>Density map: " << escape(layer.name) << " (" << layer.fraction * 100
          << "%)</h3><p>With all rings, " << layer.all_rings_fraction * 100
          << "%.</p><div style=\"overflow:auto\"><table style=\"width:auto\"><tbody>\n";
        for (int y = 0; y < r.rows; ++y) {
            o << "<tr>";
            for (int x = 0; x < r.columns; ++x) {
                const auto i = y * r.columns + x;
                if (r.board_mm2[i] == 0) {
                    o << "<td></td>";
                    continue;
                }
                const auto& c = layer.cells[i];
                o << "<td title=\"Column " << x + 1 << ", row " << y + 1 << ", board area "
                  << r.board_mm2[i] << " mm&sup2;\" style=\"white-space:nowrap;background:hsl(205,65%,"
                  << 98 - 75 * c.fraction << "%);color:" << (c.fraction > 0.63 ? "white" : "black")
                  << (c.outside || c.pair_outside ? ";outline:2px solid #d44;outline-offset:-2px" : "")
                  << "\">" << 100 * c.fraction << '%' << (c.outside ? " C" : "")
                  << (c.pair_outside ? " P" : "") << "</td>";
            }
            o << "</tr>\n";
        }
        o << "</tbody></table></div>\n";
    }
    o << "</div>\n";
    return o.str();
}

}  // namespace kr
