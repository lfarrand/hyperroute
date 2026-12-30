// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/physics_revision_diff.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <iomanip>
#include <initializer_list>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using namespace rule_json;
using Strings = std::map<std::string, std::string>;
using Key = std::pair<std::string, Strings>;

struct Report {
    std::string sha;
    bool ok;
    std::set<std::string> sections;
    std::map<Key, PhysicsRevisionSample> samples;
    std::set<std::pair<std::string, std::string>> directions;
};

std::string digest(std::string sha) {
    if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        throw std::invalid_argument("expected 64 hexadecimal digits for board SHA-256");
    for (char& c : sha)
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c + ('a' - 'A'));
    return sha;
}

std::string label(const Value& obj, const std::string& key) {
    const auto& s = text(obj, key);
    if (std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::invalid_argument("control character in " + key);
    return s;
}

bool successful(const Value& obj) {
    return !obj.obj_val.contains("ok") || get(obj, "ok", Kind::Bool).bool_val;
}

std::string number(double x) {
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof buf, x == 0 ? 0 : x, std::chars_format::general);
    return {buf, end.ptr};
}

// Shift the decimal exponent before converting back to binary. A direct scale
// of 0.07 pF by 1000 could otherwise report a regression against exactly 70 fF.
double scale(double x, int exponent) {
    if (x == 0 || exponent == 0) return x;
    std::string token = number(x);
    const auto e = token.find('e');
    if (e != std::string::npos) {
        exponent += std::stoi(token.substr(e + 1));
        token.resize(e);
    }
    token += "e" + std::to_string(exponent);
    double result = 0;
    const auto parsed = kr::from_chars_double(token.data(), token.data() + token.size(), result);
    if (parsed.ec != std::errc{} || !std::isfinite(result))
        throw std::invalid_argument("measurement outside representable range");
    return result;
}

struct Unit {
    const char* key;
    int exponent = 0;
};

std::optional<double> quantity(const Value& obj, std::initializer_list<Unit> units,
                               bool allow_negative = false) {
    std::optional<double> result;
    for (const auto& [key, exponent] : units) {
        if (!obj.obj_val.contains(key)) continue;
        const double value = get(obj, key, Kind::Number).num_val;
        if (result || (!allow_negative && value < 0))
            throw std::invalid_argument("duplicate or invalid measurement for " + std::string(key));
        result = scale(value, exponent);
    }
    return result;
}

Strings conditions(const Value& obj, Strings settings = {}) {
    if (!obj.obj_val.contains("settings")) return settings;
    const auto& s = get(obj, "settings", Kind::Object);
    fields(s, {"frequency_Hz", "frequency_kHz", "frequency_MHz", "frequency_GHz",
               "edge_time_ns", "edge_time_ps", "rise_time_ns", "rise_time_ps",
               "delay_ns", "delay_ps", "stimulus_V", "stimulus_mV", "stimulus_uV",
               "ambient_C", "extraction_scope", "model"});
    auto read = [&](std::initializer_list<Unit> units, bool signed_value = false) {
        if (auto v = quantity(s, units, signed_value)) settings[units.begin()->key] = number(*v);
    };
    read({{"frequency_Hz"}, {"frequency_kHz", 3}, {"frequency_MHz", 6}, {"frequency_GHz", 9}});
    read({{"edge_time_ns"}, {"edge_time_ps", -3}, {"rise_time_ns"}, {"rise_time_ps", -3}});
    read({{"delay_ns"}, {"delay_ps", -3}});
    read({{"stimulus_V"}, {"stimulus_mV", -3}, {"stimulus_uV", -6}}, true);
    read({{"ambient_C"}}, true);
    for (const auto* key : {"extraction_scope", "model"})
        if (s.obj_val.contains(key)) settings[key] = label(s, key);
    return settings;
}

constexpr std::array<std::string_view, 5> severities{"pass", "info", "warning", "error", "critical"};

auto rank(std::string_view severity) {
    return std::find(severities.begin(), severities.end(), severity);
}

Report read_report(std::string_view json) {
    const auto root = parse(json, {"schema_version", "board_sha256", "ok", "settings",
                                   "pairs", "load_cases", "findings"});
    Report report;
    report.sha = digest(text(root, "board_sha256"));
    report.ok = successful(root);
    const auto defaults = conditions(root);
    auto section = [&](const std::string& array, const std::string& kind) {
        if (!root.obj_val.contains(array)) return;
        report.sections.insert(kind);
        for (const auto& item : get(root, array, Kind::Array).arr_val) {
            Strings id;
            PhysicsRevisionSample sample;
            sample.ok = successful(item) && report.ok;
            sample.settings = conditions(item, defaults);
            auto measure = [&](std::initializer_list<Unit> units, bool signed_value = false) {
                if (auto v = quantity(item, units, signed_value))
                    sample.measurements.emplace(units.begin()->key, *v);
            };
            if (kind == "pair") {
                fields(item, {"aggressor_net", "victim_net", "ref_conductor", "ok", "settings",
                              "C_fF", "C_pF", "L_nH", "L_uH", "pickup_uV", "pickup_mV", "pickup_V"});
                id["aggressor_net"] = label(item, "aggressor_net");
                id["victim_net"] = label(item, "victim_net");
                if (item.obj_val.contains("ref_conductor"))
                    id["ref_conductor"] = label(item, "ref_conductor");
                else sample.ok = false;
                report.directions.emplace(id.at("aggressor_net"), id.at("victim_net"));
                measure({{"C_fF"}, {"C_pF", 3}});
                measure({{"L_nH"}, {"L_uH", 3}});
                measure({{"pickup_mV"}, {"pickup_uV", -3}, {"pickup_V", 3}});
            } else {
                for (const auto* key : {"net", "part"})
                    if (item.obj_val.contains(key)) id[key] = label(item, key);
                if (kind == "load_case") {
                    fields(item, {"name", "net", "part", "ok", "settings", "T_peak_C",
                                  "joule_mW", "joule_W", "ir_uV", "ir_mV", "ir_V"});
                    id["name"] = label(item, "name");
                    measure({{"T_peak_C"}}, true);
                    measure({{"joule_W"}, {"joule_mW", -3}});
                    measure({{"ir_mV"}, {"ir_uV", -3}, {"ir_V", 3}});
                } else {
                    fields(item, {"id", "net", "part", "ok", "settings", "severity"});
                    id["id"] = label(item, "id");
                    if (item.obj_val.contains("severity")) sample.severity = label(item, "severity");
                    if (sample.severity.empty() || sample.severity == "unassessed") sample.ok = false;
                    else if (sample.severity != "incomparable" && rank(sample.severity) == severities.end())
                        throw std::invalid_argument("unknown finding severity");
                }
            }
            if (kind != "finding" && sample.measurements.empty()) sample.ok = false;
            if (!report.samples.emplace(Key{kind, id}, std::move(sample)).second)
                throw std::invalid_argument("ambiguous duplicate " + kind + " identity");
        }
    };
    section("pairs", "pair");
    section("load_cases", "load_case");
    section("findings", "finding");
    return report;
}

void compare_settings(PhysicsRevisionRow& row) {
    const auto& a = row.baseline->settings;
    const auto& b = row.candidate->settings;
    for (const auto& [key, value] : a)
        if (!b.contains(key) || b.at(key) != value) row.differing_parameters.push_back(key);
    for (const auto& [key, value] : b)
        if (!a.contains(key)) row.differing_parameters.push_back(key);
    if (!row.differing_parameters.empty()) {
        row.status = "INCOMPARABLE_SETTINGS";
        row.ratio_reason = "incomparable_settings";
        return;
    }
    if (row.kind == "finding") return;
    auto require = [&](const char* key) {
        if (!a.contains(key)) row.differing_parameters.emplace_back(key);
    };
    require("extraction_scope");
    if (row.kind == "load_case") require("ambient_C");
    else {
        require("frequency_Hz");
        require("edge_time_ns");
        require("delay_ns");
        require("stimulus_V");
    }
    if (!row.differing_parameters.empty()) {
        row.status = "UNASSESSED";
        row.ratio_reason = "missing_settings";
    }
}

void compare_matched(PhysicsRevisionRow& row, double floor) {
    compare_settings(row);
    if (!row.status.empty()) return;
    const auto& a = *row.baseline;
    const auto& b = *row.candidate;
    row.ratio_reason = "not_applicable";
    if (row.kind == "finding") {
        if (a.severity == "incomparable" || b.severity == "incomparable") {
            row.status = "INCOMPARABLE";
            return;
        }
        const auto before = rank(a.severity);
        const auto after = rank(b.severity);
        row.status = before < after ? "REGRESSED" : before > after ? "IMPROVED" : "UNCHANGED";
        return;
    }
    bool worse = false;
    bool better = false;
    for (const auto& [key, before] : a.measurements) {
        if (!b.measurements.contains(key)) continue;
        const double delta = b.measurements.at(key) - before;
        if (!std::isfinite(delta)) throw std::invalid_argument("delta outside representable range");
        row.delta[key] = delta;
        worse |= delta > 0;
        better |= delta < 0;
    }
    const bool incomplete = row.delta.size() != a.measurements.size() ||
                            row.delta.size() != b.measurements.size();
    if (worse) row.status = "REGRESSED";
    else if (incomplete) row.status = "UNASSESSED";
    else row.status = better ? "IMPROVED" : "UNCHANGED";

    if (row.kind != "pair") return;
    if (incomplete) {
        row.ratio_reason = "incomplete_measurements";
        return;
    }
    if (!row.delta.contains("pickup_mV")) {
        row.ratio_reason = "missing_pickup";
        return;
    }
    const double denominator = b.measurements.at("pickup_mV");
    if (denominator == 0 || denominator < floor) {
        row.ratio_reason = "below_resolution_floor";
        return;
    }
    const double numerator = a.measurements.at("pickup_mV");
    const double ratio = numerator / denominator;
    if (!std::isfinite(ratio) || (ratio == 0 && numerator != 0)) {
        row.ratio_reason = "ratio_out_of_range";
        return;
    }
    row.improvement_ratio = ratio;
    row.ratio_reason.clear();
}

void classify(PhysicsRevisionRow& row, const Report& a, const Report& b, double floor) {
    if (!a.ok || !b.ok || !a.sections.contains(row.kind) || !b.sections.contains(row.kind) ||
        (row.baseline && !row.baseline->ok) || (row.candidate && !row.candidate->ok)) {
        row.status = "UNASSESSED";
        row.ratio_reason = "unassessed";
    } else if (row.baseline && row.candidate) {
        compare_matched(row, floor);
    } else {
        row.status = row.baseline ? "REMOVED" : "NEWLY_ADDED";
        row.ratio_reason = "unmatched_identity";
        if (row.kind != "pair") return;
        const auto& other = row.baseline ? b : a;
        const auto& from = row.identity.at("aggressor_net");
        const auto& to = row.identity.at("victim_net");
        if (other.directions.contains({from, to})) {
            row.status = "INCOMPARABLE";
            row.ratio_reason = "reference_mismatch";
        } else if (other.directions.contains({to, from})) {
            row.status = "INCOMPARABLE";
            row.ratio_reason = "direction_mismatch";
        }
    }
}

}  // namespace

PhysicsRevisionDiff PhysicsRevisionDiffEngine::compare(std::string_view baseline_json,
                                                        std::string_view candidate_json,
                                                        std::string_view displayed_board_sha256,
                                                        double resolution_floor_mV) {
    if (!std::isfinite(resolution_floor_mV) || resolution_floor_mV < 0)
        throw std::invalid_argument("invalid pickup resolution floor");
    auto a = read_report(baseline_json);
    auto b = read_report(candidate_json);
    PhysicsRevisionDiff result;
    result.baseline_ok = a.ok;
    result.candidate_ok = b.ok;
    result.baseline_sha256 = a.sha;
    result.candidate_sha256 = b.sha;
    result.displayed_board_sha256 = digest(std::string(displayed_board_sha256));
    result.displayed_board_needs_extraction = !b.ok || result.displayed_board_sha256 != b.sha;
    result.resolution_floor_mV = resolution_floor_mV;
    std::map<Key, PhysicsRevisionRow> rows;
    for (auto& [key, sample] : a.samples) rows[key].baseline = std::move(sample);
    for (auto& [key, sample] : b.samples) {
        if (key.first != "finding" && !sample.ok) result.displayed_board_needs_extraction = true;
        rows[key].candidate = std::move(sample);
    }
    for (auto& [key, row] : rows) {
        row.kind = key.first;
        row.identity = key.second;
        classify(row, a, b, resolution_floor_mV);
        result.has_individual_regression |= row.status == "REGRESSED";
        result.rows.push_back(std::move(row));
    }
    std::stable_partition(result.rows.begin(), result.rows.end(),
                          [](const auto& row) { return row.status == "REGRESSED"; });
    return result;
}

namespace {

void write_strings(std::ostream& out, const Strings& values) {
    out << '{';
    bool first = true;
    for (const auto& [key, value] : values) {
        if (!first) out << ',';
        out << std::quoted(key) << ':' << std::quoted(value);
        first = false;
    }
    out << '}';
}

void write_sample(std::ostream& out, const std::optional<PhysicsRevisionSample>& sample) {
    if (!sample) {
        out << "null";
        return;
    }
    out << "{\"ok\":" << sample->ok << ",\"settings\":";
    write_strings(out, sample->settings);
    if (!sample->severity.empty()) out << ",\"severity\":" << std::quoted(sample->severity);
    for (const auto& [key, value] : sample->measurements)
        out << ',' << std::quoted(key) << ':' << number(value);
    out << '}';
}

std::vector<std::string> metrics(const PhysicsRevisionRow& row) {
    if (row.kind == "pair") return {"pickup_mV", "C_fF", "L_nH"};
    if (row.kind == "load_case") return {"T_peak_C", "joule_W", "ir_mV"};
    return {"severity"};
}

}  // namespace

std::string PhysicsRevisionDiff::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"schema_version\":1,\"baseline_sha256\":" << std::quoted(baseline_sha256)
        << ",\"candidate_sha256\":" << std::quoted(candidate_sha256)
        << ",\"displayed_board_sha256\":" << std::quoted(displayed_board_sha256)
        << ",\"displayed_board_needs_extraction\":" << displayed_board_needs_extraction
        << ",\"baseline_ok\":" << baseline_ok << ",\"candidate_ok\":" << candidate_ok
        << ",\"has_individual_regression\":" << has_individual_regression
        << ",\"resolution_floor_mV\":" << number(resolution_floor_mV) << ",\"rows\":[";
    bool first = true;
    for (const auto& row : rows) {
        if (!first) out << ',';
        first = false;
        out << "{\"kind\":" << std::quoted(row.kind) << ",\"identity\":";
        write_strings(out, row.identity);
        out << ",\"status\":" << std::quoted(row.status) << ",\"differing_parameters\":[";
        for (std::size_t i = 0; i < row.differing_parameters.size(); ++i) {
            if (i) out << ',';
            out << std::quoted(row.differing_parameters[i]);
        }
        out << "],\"baseline\":";
        write_sample(out, row.baseline);
        out << ",\"candidate\":";
        write_sample(out, row.candidate);
        if (row.kind != "finding") {
            for (const auto& key : metrics(row))
                out << ",\"delta_" << key << "\":"
                    << (row.delta.contains(key) ? number(row.delta.at(key)) : "null");
        }
        const auto ratio = row.improvement_ratio ? number(*row.improvement_ratio) : "null";
        out << ",\"improvement_ratio\":" << ratio << ",\"ratio\":" << ratio << ",\"ratio_reason\":";
        if (row.ratio_reason.empty()) out << "null";
        else out << std::quoted(row.ratio_reason);
        out << '}';
    }
    out << "]}\n";
    return out.str();
}

namespace {

std::string escape(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

// Encode every non-alphanumeric byte, including the escape marker itself.
std::string fragment(const std::string& type, const std::string& name) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string result = type + "-";
    for (unsigned char c : name) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            result += static_cast<char>(c);
        else {
            result += '_';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }
    return result;
}

struct Anchor {
    std::string label;
    std::vector<std::size_t> rows;
};

using Index = std::map<std::string, Anchor>;

std::string describe(const PhysicsRevisionRow& row, Index* index, std::size_t n) {
    auto link = [&](const std::string& key) {
        const auto& value = row.identity.at(key);
        if (!index) return value;
        const std::string type = key == "part" ? "part" : "net";
        const auto id = fragment(type, value);
        auto& anchor = (*index)[id];
        anchor.label = type + " " + escape(value);
        if (anchor.rows.empty() || anchor.rows.back() != n) anchor.rows.push_back(n);
        return "<a href=\"#" + id + "\">" + escape(value) + "</a>";
    };
    if (row.kind == "pair") {
        const auto ref = row.identity.contains("ref_conductor") ? link("ref_conductor") : "unknown";
        return link("aggressor_net") + " → " + link("victim_net") + " (ref " + ref + ")";
    }
    std::string title = row.identity.at(row.kind == "finding" ? "id" : "name");
    if (index) title = escape(title);
    for (const auto* key : {"net", "part"})
        if (row.identity.contains(key)) title += " / " + link(key);
    return title;
}

std::string display(double value, int precision = 8) {
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::general, precision);
    return {buf, end.ptr};
}

std::string reading(const std::optional<PhysicsRevisionSample>& sample, const std::string& metric) {
    if (!sample || !sample->ok) return "—";
    if (metric == "severity") return sample->severity;
    if (!sample->measurements.contains(metric)) return "—";
    return display(sample->measurements.at(metric));
}

constexpr auto page = R"(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Physics revision comparison</title><style>
:root{color-scheme:light dark}body{font:1rem/1.5 system-ui,sans-serif;margin:1.25rem;overflow-wrap:anywhere}
@media(prefers-color-scheme:light){body{color:#142337;background:#fff}a{color:#004c99}}
@media(prefers-color-scheme:dark){body{color:#f4f6fa;background:#15191f}a{color:#9bd3ff}}
@media(prefers-contrast:more),(forced-colors:active){body{color:CanvasText;background:Canvas}a{color:LinkText}}
a:focus-visible,:target,div:focus-visible{outline:3px solid currentColor;outline-offset:2px}
div{overflow:auto}table{width:100%;border-collapse:collapse;font-variant-numeric:tabular-nums}
caption,th,td{text-align:left;padding:.5rem}td,th{border-bottom:1px solid currentColor}
thead th:nth-child(n+4),tbody td:not([rowspan]){text-align:right;white-space:nowrap}a{display:inline-block;min-height:24px}
[role=alert]{border-inline-start:4px solid;padding-inline:1rem;font-weight:bold}
</style><body><main><h1>Physics revision comparison</h1>
)";

std::string render(const PhysicsRevisionDiff& diff, bool html) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    if (html) out << page;
    auto warning = [&](const char* message) {
        if (html) out << "<p role=\"alert\">";
        out << message << (html ? "</p>\n" : "\n");
    };
    if (diff.displayed_board_needs_extraction)
        warning("Displayed board needs extraction. This comparison applies only to the baseline and candidate.");
    if (!diff.baseline_ok) warning("Baseline extraction failed.");
    if (!diff.candidate_ok) warning("Candidate extraction failed.");
    if (diff.has_individual_regression) warning("Individual regressions are listed first.");
    const auto br = html ? "<br>\n" : "\n";
    out << "Baseline SHA-256 " << diff.baseline_sha256 << br
        << "Candidate SHA-256 " << diff.candidate_sha256 << br
        << "Displayed SHA-256 " << diff.displayed_board_sha256 << br;
    if (html) out << "<div tabindex=\"0\" role=\"region\" aria-label=\"Revision comparison\"><table>"
                     "<caption>Candidate minus baseline. Pickup ratio is baseline divided by candidate.</caption><thead><tr>";
    constexpr std::array<std::string_view, 7> headers{"Item", "Status", "Metric", "Baseline", "Candidate", "Delta", "Pickup ratio"};
    for (const auto name : headers) {
        if (html) out << "<th scope=\"col\">" << name << "</th>";
        else out << name << (name == headers.back() ? "\n" : "\t");
    }
    if (html) out << "</tr></thead>\n";
    Index index;
    std::size_t n = 0;
    for (const auto& row : diff.rows) {
        const auto title = describe(row, html ? &index : nullptr, ++n);
        std::string status = row.status;
        for (const auto& key : row.differing_parameters) status += " " + key;
        if (!row.ratio_reason.empty() && row.ratio_reason != "not_applicable")
            status += " (" + row.ratio_reason + ")";
        auto keys = metrics(row);
        if (row.kind != "finding") {
            std::erase_if(keys, [&](const auto& key) {
                return (!row.baseline || !row.baseline->measurements.contains(key)) &&
                       (!row.candidate || !row.candidate->measurements.contains(key));
            });
            if (keys.empty()) keys.emplace_back("—");
        }
        bool first = true;
        for (const auto& key : keys) {
            const auto before = reading(row.baseline, key);
            const auto after = reading(row.candidate, key);
            const auto delta = row.delta.contains(key) ? display(row.delta.at(key)) : "—";
            const auto ratio = key == "pickup_mV" && row.improvement_ratio
                                   ? display(*row.improvement_ratio, 4) + "x" : "—";
            if (html) {
                if (first) {
                    out << "<tbody id=\"row-" << n << "\"><tr><th scope=\"rowgroup\" rowspan=\"" << keys.size()
                        << "\">" << title << "</th><td rowspan=\"" << keys.size() << "\">" << status << "</td>";
                } else out << "<tr>";
                out << "<th scope=\"row\">" << key << "</th><td>" << before << "</td><td>" << after
                    << "</td><td>" << delta << "</td><td>" << ratio << "</td></tr>\n";
            } else {
                out << title << '\t' << status << '\t' << key << '\t' << before << '\t'
                    << after << '\t' << delta << '\t' << ratio << '\n';
            }
            first = false;
        }
        if (html) out << "</tbody>\n";
    }
    if (html) {
        out << "</table></div><nav aria-label=\"Affected nets and parts\">";
        for (const auto& [id, anchor] : index) {
            out << "<p id=\"" << id << "\">" << anchor.label;
            for (auto ref : anchor.rows) out << " <a href=\"#row-" << ref << "\">Item " << ref << "</a>";
            out << "</p>";
        }
        out << "</nav></main></body></html>\n";
    }
    return out.str();
}

}  // namespace

std::string PhysicsRevisionDiff::html() const { return render(*this, true); }
std::string PhysicsRevisionDiff::text() const { return render(*this, false); }

}  // namespace kr
