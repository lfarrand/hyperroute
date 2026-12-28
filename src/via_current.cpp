// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_current.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>
#include <utility>

namespace kr {
namespace {

std::string json_text(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') o << '\\' << ch;
        else if (c < 0x20u)
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        else o << ch;
    }
    o << '"';
    return o.str();
}

std::string json_number(double v) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(9) << v;
    return o.str();
}

std::string html_text(std::string_view s) {
    std::string out;
    for (const char ch : s) {
        if (ch == '&') out += "&amp;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else if (ch == '"') out += "&quot;";
        else out += ch;
    }
    return out;
}

}  // namespace

const char* via_current_status_text(ViaCurrentStatus status) {
    switch (status) {
        case ViaCurrentStatus::WithinLimit: return "within_limit";
        case ViaCurrentStatus::AboveLimit: return "above_limit";
        case ViaCurrentStatus::Unassessed: break;
    }
    return "unassessed";
}

double stackup_via_span_um(const ThermalDcStackup& stackup, int top_layer, int bot_layer) {
    const int L = stackup.num_layers();
    if (L <= 1) return kDefaultBoardThicknessUm;
    const int lo = std::clamp(std::min(top_layer, bot_layer), 0, L - 1);
    const int hi = std::clamp(std::max(top_layer, bot_layer), 0, L - 1);
    if (hi <= lo) return kDefaultBoardThicknessUm;
    double span = 0.5 * (stackup.layer_thickness_um[static_cast<std::size_t>(lo)] +
                         stackup.layer_thickness_um[static_cast<std::size_t>(hi)]);
    for (int l = lo; l < hi; ++l) {
        span += stackup.dielectric_um[static_cast<std::size_t>(l)];
        if (l > lo) span += stackup.layer_thickness_um[static_cast<std::size_t>(l)];
    }
    return span;
}

ViaCurrentReport check_via_currents(const ThermalDcStackup& stackup, const DcNetSolveResult& dc,
                                    double delta_t_c) {
    ViaCurrentReport report;
    report.net = dc.net;
    report.ambient_c = dc.assumptions.ambient_c;
    report.delta_t_c = delta_t_c;

    CurrentSizingConfig cfg;
    cfg.model = SizingModel::Ipc2152Universal;
    cfg.delta_t_c = delta_t_c;
    cfg.ambient_temp_c = report.ambient_c;

    for (const auto& via : dc.vias) {
        ViaCurrentRow row;
        row.via = via;
        row.top_layer_name = dc.assumptions.layer_names.at(static_cast<std::size_t>(via.top_layer));
        row.bot_layer_name = dc.assumptions.layer_names.at(static_cast<std::size_t>(via.bot_layer));

        ViaBarrelSpec spec;
        spec.drill_um = via.drill_um;
        spec.copper_filled = via.copper_filled;
        spec.plating_thickness_um = via.plating_um;
        spec.barrel_span_length_um = stackup_via_span_um(stackup, via.top_layer, via.bot_layer);
        spec.span_source = ThicknessSource::Stackup;
        spec.from_layer = row.top_layer_name;
        spec.to_layer = row.bot_layer_name;
        const auto limit = via_barrel_ampacity_a(spec, cfg);
        if (limit.resolved) row.limit_a = limit.ampacity_a;

        if (via.interval_current_a.empty()) {
            row.reason = "the solver has no barrel for this via";
        } else if (!row.limit_a) {
            row.reason = limit.unresolved_reason;
        } else if (via.current_a <= *row.limit_a + 1e-9) {
            row.status = ViaCurrentStatus::WithinLimit;
        } else {
            row.status = ViaCurrentStatus::AboveLimit;
        }

        if (row.status == ViaCurrentStatus::Unassessed) ++report.unassessed;
        if (row.status == ViaCurrentStatus::AboveLimit) {
            ++report.above_limit;
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::fixed << std::setprecision(3) << (via.pth ? "PTH pad " : "Via ") << via.id << " on net " << dc.net
                << " at (" << via.pos_um.x / 1000.0 << ", " << via.pos_um.y / 1000.0 << ") mm carries "
                << via.current_a << " A. The limit is " << *row.limit_a << " A for a rise of "
                << delta_t_c << " C.";
            ViaCurrentFinding finding;
            finding.code = via.pth ? "dc.pth_barrel_current" : "dc.via_barrel_current";
            finding.severity = "error";
            finding.net = dc.net;
            finding.via_id = via.id;
            finding.pos_um = via.pos_um;
            finding.current_a = via.current_a;
            finding.limit_a = *row.limit_a;
            finding.message = msg.str();
            report.findings.push_back(std::move(finding));
        }
        report.vias.push_back(std::move(row));
    }
    return report;
}

std::string format_via_current_json(const ViaCurrentReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"net\":" << json_text(report.net) << ",\"disclaimer\":" << json_text(report.disclaimer)
      << ",\"ambient_c\":" << json_number(report.ambient_c)
      << ",\"delta_t_c\":" << json_number(report.delta_t_c)
      << ",\"passed\":" << (report.passed() ? "true" : "false")
      << ",\"above_limit\":" << report.above_limit << ",\"unassessed\":" << report.unassessed
      << ",\"vias\":[";
    for (std::size_t i = 0; i < report.vias.size(); ++i) {
        const auto& row = report.vias[i];
        const auto& via = row.via;
        if (i) o << ',';
        o << "{\"id\":" << json_text(via.id);
        if (via.pth) o << ",\"kind\":\"pth\"";
        if (via.copper_filled) o << ",\"copper_filled\":true";
        o << ",\"x_um\":" << json_number(via.pos_um.x)
          << ",\"y_um\":" << json_number(via.pos_um.y)
          << ",\"from_layer\":" << json_text(row.top_layer_name)
          << ",\"to_layer\":" << json_text(row.bot_layer_name)
          << ",\"drill_um\":" << json_number(via.drill_um)
          << ",\"plating_um\":" << json_number(via.plating_um)
          << ",\"barrel_resistance_ohm\":" << json_number(via.barrel_resistance_ohm)
          << ",\"voltage_drop_v\":" << json_number(via.voltage_drop_v)
          << ",\"interval_current_a\":[";
        for (std::size_t k = 0; k < via.interval_current_a.size(); ++k)
            o << (k ? "," : "") << json_number(via.interval_current_a[k]);
        o << "],\"current_a\":" << json_number(via.current_a)
          << ",\"limit_a\":" << (row.limit_a ? json_number(*row.limit_a) : "null")
          << ",\"status\":" << json_text(via_current_status_text(row.status))
          << ",\"reason\":" << (row.reason.empty() ? "null" : json_text(row.reason)) << '}';
    }
    o << "],\"findings\":[";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        if (i) o << ',';
        o << "{\"code\":" << json_text(f.code) << ",\"severity\":" << json_text(f.severity)
          << ",\"net\":" << json_text(f.net) << ",\"via\":" << json_text(f.via_id)
          << ",\"x_um\":" << json_number(f.pos_um.x) << ",\"y_um\":" << json_number(f.pos_um.y)
          << ",\"current_a\":" << json_number(f.current_a)
          << ",\"limit_a\":" << json_number(f.limit_a)
          << ",\"message\":" << json_text(f.message) << '}';
    }
    o << "]}";
    return o.str();
}

std::string format_via_current_list_json(const std::vector<ViaCurrentReport>& reports) {
    std::string out = "[";
    for (std::size_t i = 0; i < reports.size(); ++i) {
        if (i) out += ',';
        out += format_via_current_json(reports[i]);
    }
    return out + "]";
}

std::string render_via_current_html(const ViaCurrentReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3);
    o << "<section class=\"via-currents\"><h3>Via currents: <code>" << html_text(report.net)
      << "</code> &mdash; " << (report.passed() ? "PASS" : "FAIL") << "</h3><p>"
      << report.vias.size() << " vias &middot; " << report.above_limit << " above the limit &middot; "
      << report.unassessed << " unassessed &middot; permitted rise " << report.delta_t_c
      << " C above " << report.ambient_c << " C &middot; " << html_text(report.disclaimer) << "</p>";
    if (!report.vias.empty()) {
        o << "<table><thead><tr><th>Via</th><th>X (mm)</th><th>Y (mm)</th><th>Layers</th>"
          << "<th>Drill (mm)</th><th>Plating (&micro;m)</th><th>I (A)</th><th>Limit (A)</th>"
          << "<th>Status</th></tr></thead><tbody>";
        for (const auto& row : report.vias) {
            const auto& via = row.via;
            o << "<tr><td><code>" << (via.pth ? "PTH " : "")
              << html_text(via.id) << (via.copper_filled ? " (copper fill)" : "") << "</code></td><td>" << via.pos_um.x / 1000.0
              << "</td><td>" << via.pos_um.y / 1000.0 << "</td><td>" << html_text(row.top_layer_name)
              << " to " << html_text(row.bot_layer_name) << "</td><td>" << via.drill_um / 1000.0
              << "</td><td>" << via.plating_um << "</td><td>" << via.current_a << "</td><td>";
            if (row.limit_a) o << *row.limit_a;
            else o << "n/a";
            o << "</td><td>" << via_current_status_text(row.status);
            if (!row.reason.empty()) o << ": " << html_text(row.reason);
            o << "</td></tr>";
        }
        o << "</tbody></table>";
    }
    if (!report.findings.empty()) {
        o << "<ul>";
        for (const auto& f : report.findings)
            o << "<li><code>" << html_text(f.code) << "</code> (" << html_text(f.severity)
              << "): " << html_text(f.message) << "</li>";
        o << "</ul>";
    }
    o << "</section>";
    return o.str();
}

}  // namespace kr
