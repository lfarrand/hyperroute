// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/verification_scorecard.hpp"

#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace kr {
namespace {
using namespace std::literals;
using detail::JsonValue;
constexpr std::array domains{"BOM_STOCK"sv, "EM_SI"sv, "SPICE"sv, "ERC_DRC_PARITY"sv,
                             "DFM_DFA_CPL_AUDIT"sv, "THERMAL_DC"sv, "MECHANICAL_3D"sv, "FIRMWARE"sv};

bool present(std::string_view value) {
    return value.find_first_not_of(" \r\n\t") != value.npos;
}

bool valid(const VerificationIdentity& id) {
    return present(id.board_id) && present(id.variant_id) && id.board_sha256.size() == 64 &&
           id.board_sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
}

void check_domain(const std::string& domain) {
    if (std::find(domains.begin(), domains.end(), domain) == domains.end())
        throw std::invalid_argument("Unknown verification domain: " + domain);
}

VerificationGate assess(const VerificationSnapshot& in, const std::string& domain) {
    VerificationGate g;
    g.domain = domain;
    g.required = in.required.contains(domain);
    const auto report = in.evidence_json.find(domain);
    if (report == in.evidence_json.end()) {
        g.reason = "Missing report";
        return g;
    }
    JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(report->second).parse(root, error) || root.kind != JsonValue::Kind::Object) {
        g.reason = "Invalid evidence JSON";
        return g;
    }
    const auto field = [&](const std::string& key) -> const JsonValue& {
        static const JsonValue missing;
        const auto it = root.obj_val.find(key);
        return it == root.obj_val.end() ? missing : it->second;
    };
    const auto str = [&](const std::string& key) -> const std::string& { return field(key).str_val; };
    g.artifact = {str("board_id"), str("artifact_variant_id"), str("artifact_board_sha256")};
    g.job_id = str("job_id");
    g.metric = str("metric");
    g.unit = str("unit");
    g.age = str("age");
    g.source_report = str("source_report");
    g.evidence_link = str("evidence_link");
    const auto& count = field("check_count");
    const auto& status = str("status");
    if (!valid(in.active) || !valid(g.artifact)) {
        g.reason = "Invalid board identity";
        return g;
    }

    const bool changed = in.active.board_sha256 != g.artifact.board_sha256;
    const bool foreign = in.active.board_id != g.artifact.board_id || in.active.variant_id != g.artifact.variant_id;
    if (changed || foreign) {
        g.warning = "Shown board " + in.active.board_sha256.substr(0, 12) + " differs from " + domain +
                    " artifact " + g.artifact.board_sha256 + " — re-run required";
    }
    if (foreign) {
        g.status = "FOREIGN_VARIANT";
        g.icon = "↗";
        g.reason = "Different board or variant: " + g.artifact.board_id + " / " + g.artifact.variant_id;
    } else if (changed || g.job_id != in.job_id) {
        g.status = "STALE";
        g.icon = "!";
        g.reason = changed ? "Stale artifact" : "Different job";
    } else if (field("schema_version").int_val != VerificationScorecard::schema_version ||
               str("domain") != domain || !field("verified").bool_val || !present(in.job_id) ||
               !present(g.source_report)) {
        g.reason = "Unverified report";
    } else if (status == "SKIPPED") {
        g.status = status;
        g.icon = "–";
        g.reason = "Skipped";
    } else if (status == "FAIL") {
        g.status = status;
        g.icon = "×";
        g.reason = "Failed";
    } else if (status == "UNASSESSED") {
        g.reason = "Not run";
    } else if (status != "SIGNED" || !count.is_int || count.int_val < 0 ||
               !present(g.metric) || !present(g.age) || field("unit").kind != JsonValue::Kind::String ||
               field("evidence_link").kind != JsonValue::Kind::String) {
        g.reason = "Invalid result";
    } else if (count.int_val == 0) {
        g.reason = "Empty group";
    } else {
        g.status = status;
        g.icon = "✓";
    }
    return g;
}

VerificationSummary summarize(const VerificationSnapshot& in, bool firmware) {
    for (const auto& domain : in.required) check_domain(domain);
    for (const auto& entry : in.evidence_json) check_domain(entry.first);
    VerificationSummary out;
    out.active = in.active;
    out.job_id = in.job_id;
    auto& blocks = out.blocking_reasons;
    for (const auto& hold : in.manual_holds)
        blocks.push_back(present(hold) ? hold : "Open manual review");
    if (!in.release_approval) blocks.emplace_back("Release decision unavailable");
    else if (*in.release_approval != in.active || !valid(in.active))
        blocks.emplace_back("Release approval belongs to another revision");

    for (const auto domain : domains) {
        if (domain == "FIRMWARE" && !firmware) continue;
        const auto& g = out.gates.emplace_back(assess(in, std::string(domain)));
        if (!g.required) continue;
        ++out.total_required_gates;
        if (g.status == "SIGNED") ++out.current_signed_required_gates;
        else blocks.push_back(g.domain + ": " + g.reason);
    }
    if (!out.total_required_gates) blocks.emplace_back("No required gates");
    const bool signed_all = out.total_required_gates && out.current_signed_required_gates == out.total_required_gates;
    out.auto_status = signed_all ? "ALL_AUTO_GATES_SIGNED" : "AUTO_GATES_INCOMPLETE";
    out.release_status = blocks.empty() ? "RELEASE_APPROVED" : "RELEASE_ON_HOLD";
    out.banner = signed_all ? "DESIGN SIGNED" : "DESIGN INCOMPLETE";
    out.banner += blocks.empty() ? " — RELEASE APPROVED" : " — RELEASE ON HOLD";
    return out;
}

std::string delta(const VerificationGate& before, const VerificationGate& after) {
    if (before.status == after.status) return "unchanged";
    if (after.status == "STALE") return "newly_stale";
    if (after.status == "SIGNED") return "improved";
    if (before.status == "SIGNED" || after.status == "FAIL" || after.status == "FOREIGN_VARIANT")
        return "regressed";
    // Skipping or omitting a previously failed check is no improvement in readiness.
    return "unchanged";
}
}  // namespace

VerificationScorecard VerificationScorecardAggregator::aggregate(const VerificationSnapshot& live,
                                                                 const VerificationSnapshot* baseline) {
    const auto has_firmware = [](const VerificationSnapshot& s) {
        return s.required.contains("FIRMWARE") || s.evidence_json.contains("FIRMWARE");
    };
    // Both columns use the same domain order even when only one includes firmware.
    const bool firmware = has_firmware(live) || (baseline && has_firmware(*baseline));
    VerificationScorecard result;
    result.live_snapshot = summarize(live, firmware);
    if (baseline) {
        result.baseline_snapshot = summarize(*baseline, firmware);
        for (std::size_t i = 0; i < result.live_snapshot.gates.size(); ++i) {
            const auto& gate = result.live_snapshot.gates[i];
            result.deltas.emplace(gate.domain, delta(result.baseline_snapshot->gates[i], gate));
        }
    }
    return result;
}

std::string VerificationSummary::count() const {
    return std::to_string(current_signed_required_gates) + "/" + std::to_string(total_required_gates) + " GATES";
}

namespace {
std::string quote(std::string_view s) {
    std::string out = "\"";
    constexpr auto hex = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string summary_json(const VerificationSummary& s) {
    std::string out = R"({"board_id":)" + quote(s.active.board_id) +
        R"(,"active_variant_id":)" + quote(s.active.variant_id) +
        R"(,"active_board_sha256":)" + quote(s.active.board_sha256) +
        R"(,"job_id":)" + quote(s.job_id) +
        R"(,"current_signed_required_gates":)" + std::to_string(s.current_signed_required_gates) +
        R"(,"total_required_gates":)" + std::to_string(s.total_required_gates) +
        R"(,"auto_status":)" + quote(s.auto_status) + R"(,"release_status":)" + quote(s.release_status) +
        R"(,"banner":)" + quote(s.banner) + R"(,"blocking_reasons":[)";
    for (const auto& reason : s.blocking_reasons) {
        if (out.back() != '[') out += ',';
        out += quote(reason);
    }
    out += R"(],"gates":[)";
    for (const auto& g : s.gates) {
        if (out.back() != '[') out += ',';
        out += R"({"domain":)" + quote(g.domain) + R"(,"required":)" + (g.required ? "true" : "false") +
            R"(,"status":)" + quote(g.status) + R"(,"icon":)" + quote(g.icon) +
            R"(,"reason":)" + quote(g.reason) + R"(,"warning":)" + quote(g.warning) +
            R"(,"board_id":)" + quote(g.artifact.board_id) + R"(,"artifact_variant_id":)" + quote(g.artifact.variant_id) +
            R"(,"artifact_board_sha256":)" + quote(g.artifact.board_sha256) + R"(,"job_id":)" + quote(g.job_id) +
            R"(,"metric":)" + quote(g.metric) + R"(,"unit":)" + quote(g.unit) + R"(,"age":)" + quote(g.age) +
            R"(,"source_report":)" + quote(g.source_report) + R"(,"evidence_link":)" + quote(g.evidence_link) + "}";
    }
    return out + "]}";
}

std::string identity(const VerificationSummary& s) {
    return s.active.board_id + " / " + s.active.variant_id + " / " + s.active.board_sha256 + " / job " + s.job_id;
}
}  // namespace

std::string VerificationDelta::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << R"({"complete":)" << (complete ? "true" : "false")
        << R"(,"before_sha256":)" << quote(before_sha256) << R"(,"after_sha256":)" << quote(after_sha256)
        << R"(,"rules_sha256":)" << quote(rules_sha256)
        << R"(,"models_before_sha256":)" << quote(models_before_sha256)
        << R"(,"models_after_sha256":)" << quote(models_after_sha256)
        << R"(,"drc_before":)" << drc_before << R"(,"drc_after":)" << drc_after
        << R"(,"erc_before":)" << erc_before << R"(,"erc_after":)" << erc_after
        << R"(,"hs_checks_before":)" << hs_checks_before << R"(,"hs_checks_after":)" << hs_checks_after
        << R"(,"spice_margin_delta":)" << spice_margin_delta << R"(,"thermal_delta_c":)" << thermal_delta_c;
    auto write = [&](const char* name, const auto& metrics, const auto& faults) {
        out << ",\"" << name << "\":{";
        bool comma = false;
        for (const auto& [key, value] : metrics) {
            if (comma) out << ',';
            out << quote(key) << ':' << value;
            comma = true;
        }
        out << "},\"faults_" << name << "\":[";
        comma = false;
        for (const auto& fault : faults) {
            if (comma) out << ',';
            out << quote(fault);
            comma = true;
        }
        out << ']';
    };
    write("before", before, faults_before);
    write("after", after, faults_after);
    out << R"(,"refusal":)" << quote(refusal) << '}';
    return out.str();
}

std::string VerificationScorecard::json() const {
    std::string out = R"({"schema_version":)" + std::to_string(schema_version) +
        R"(,"live_snapshot":)" + summary_json(live_snapshot) +
        R"(,"baseline_snapshot":)" + (baseline_snapshot ? summary_json(*baseline_snapshot) : "null") +
        R"(,"deltas":{)";
    for (const auto& [domain, change] : deltas) {
        if (out.back() != '{') out += ',';
        out += quote(domain) + ":" + quote(change);
    }
    out += "}";
    if (edit) out += R"(,"edit":)" + edit->json();
    return out + "}";
}

std::string VerificationScorecard::text() const {
    std::string out = "Current Live · " + live_snapshot.count() + " · " + live_snapshot.banner + "\n" +
                      identity(live_snapshot) + "\n";
    for (const auto& reason : live_snapshot.blocking_reasons) out += "- " + reason + "\n";
    if (baseline_snapshot)
        out += "Baseline Brief · " + baseline_snapshot->count() + " · " + identity(*baseline_snapshot) + "\n";
    for (std::size_t i = 0; i < live_snapshot.gates.size(); ++i) {
        const auto& g = live_snapshot.gates[i];
        out += g.domain + (g.required ? " " : " (optional) ");
        if (baseline_snapshot) out += baseline_snapshot->gates.at(i).status + " → " + deltas.at(g.domain) + " → ";
        out += g.icon + " " + g.status + " " + g.reason + " | " + g.metric + " " + g.unit + " | " + g.age +
               " | " + g.source_report + " | " + g.evidence_link + "\n";
        if (!g.warning.empty()) out += "! " + g.warning + "\n";
    }
    return out;
}

namespace {
std::string escape(std::string_view value) {
    std::string out;
    for (char ch : value) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += ch;
        }
    }
    return out;
}

// Admit only report-relative paths and anchors. No schemes, network paths,
// backslashes, encoded separators or parent segments. Other values stay text.
bool local_link(std::string_view path) {
    return !path.empty() && path.front() != '/' && path.find("..") == path.npos &&
           path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-#") == path.npos;
}

std::string panel(const VerificationSummary& s, bool baseline) {
    std::string out = baseline ? "<section class=\"baseline\"><strong>Baseline Brief" :
                                 "<section class=\"live\"><strong>Current Live";
    out += " · " + s.count() + "</strong><div>" + escape(identity(s)) + "</div>";
    for (const auto& g : s.gates) {
        out += "<div class=\"gate\"><b>" + escape(g.domain) + (g.required ? "" : " (optional)") +
               "</b><strong><span aria-hidden=\"true\">" + escape(g.icon) + "</span> " + escape(g.status) +
               "</strong><span>" + escape(g.metric) + "</span><span>" + escape(g.unit) +
               "</span><span>Age " + escape(g.age.empty() ? "—" : g.age) + "</span><div class=\"detail\">";
        if (!g.reason.empty()) out += escape(g.reason) + " · ";
        out += "Source " + escape(g.source_report.empty() ? "—" : g.source_report);
        if (local_link(g.evidence_link))
            out += " · <a href=\"" + escape(g.evidence_link) + "\">" + escape(g.domain) + " evidence</a>";
        else if (!g.evidence_link.empty()) out += " · " + escape(g.evidence_link);
        if (!g.warning.empty()) out += "<div class=\"warn\">! " + escape(g.warning) + "</div>";
        out += "</div></div>";
    }
    return out + "</section>";
}

constexpr auto style = R"css(<style>
.kr-score{color-scheme:light dark;--ink:#17202a;--page:#fff;--amber:#784200;
 color:var(--ink);background:var(--page);font: max(12px, .875rem)/1.5 system-ui,sans-serif;
 font-variant-numeric:tabular-nums;overflow-wrap:anywhere;padding:.6em;container-type:inline-size}
.kr-score .warn{color:var(--amber);font-weight:700}
.kr-score summary,.kr-score label,.kr-score a{cursor:pointer;min-height:24px}
.kr-score a{display:inline-block;color:inherit;text-decoration:underline}
.kr-score label{display:flex;align-items:center;gap:.4em}
.kr-score :focus-visible{outline:3px solid currentColor;outline-offset:2px}
.kr-score .gate{display:grid;gap:.15em .6em;border-top:1px solid;padding:.4em 0;
 grid-template-columns:repeat(2,minmax(0,1fr))}
.kr-score .detail{grid-column:1/-1}
.kr-score .baseline,.kr-score label:has(:checked)~.live{display:none}
.kr-score label:has(:checked)~.baseline{display:block}
@container (min-width:38em){.kr-score .gate{grid-template-columns:2fr 1.6fr 1fr 1fr 1fr}}
@media (prefers-color-scheme: light){.kr-score{color-scheme:light}}
@media (prefers-color-scheme: dark){.kr-score{--ink:#f6f8fa;--page:#151a21;--amber:#ffd187}}
@media (prefers-contrast: more),(forced-colors: active){.kr-score{--ink:CanvasText;--page:Canvas;--amber:CanvasText}
.kr-score .warn{border:2px solid;padding:.2em}}
@media (prefers-reduced-motion: reduce){.kr-score *{transition:none;animation:none}}
</style>)css";
}  // namespace

std::string VerificationScorecard::html(bool expanded) const {
    const auto& live = live_snapshot;
    std::string out = style;
    out += "<aside class=\"kr-score\" aria-label=\"Verification gates\"><header role=\"status\" aria-live=\"polite\""
           " aria-atomic=\"true\"><strong>Current Live · " + live.count() + "</strong><div>" +
           escape(live.auto_status) + "</div><strong>" + escape(live.banner) + "</strong>";
    if (!live.blocking_reasons.empty())
        out += "<div class=\"warn\">! " + escape(live.blocking_reasons.front()) + "</div>";
    for (const auto& gate : live.gates) {
        if (!gate.warning.empty()) {
            out += "<div class=\"warn\">! " + escape(gate.warning) + "</div>";
            break;
        }
    }
    out += "</header>";
    out += expanded ? "<details open>" : "<details>";
    out += "<summary>Verification details</summary>";
    if (!live.blocking_reasons.empty()) {
        out += "<ol aria-label=\"Live release blockers\">";
        for (const auto& reason : live.blocking_reasons) out += "<li>" + escape(reason) + "</li>";
        out += "</ol>";
    }
    if (baseline_snapshot) {
        out += "<label><input type=\"checkbox\">Show Baseline Brief instead of Current Live</label>";
        out += panel(*baseline_snapshot, true);
    }
    out += panel(live, false);
    if (baseline_snapshot) {
        out += "<section><strong>Baseline Brief · " + baseline_snapshot->count() + " → Current Live · " +
               live.count() + "</strong>";
        for (std::size_t i = 0; i < live.gates.size(); ++i) {
            const auto& g = live.gates[i];
            out += "<div class=\"gate\"><b>" + escape(g.domain) + "</b><span>" +
                   escape(baseline_snapshot->gates.at(i).status) + " → " + escape(g.status) +
                   "</span><span>" + escape(deltas.at(g.domain)) + "</span></div>";
        }
        out += "</section>";
    }
    return out + "</details></aside>";
}

}  // namespace kr
