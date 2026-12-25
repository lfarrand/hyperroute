// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layout_template.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "name_hint.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using detail::JsonValue;
using Kind = JsonValue::Kind;

constexpr double kMaxMm = 500.0;
constexpr double kMaxFigure = 1e5;

struct BadTemplate : std::runtime_error {
    using std::runtime_error::runtime_error;
};

[[noreturn]] void bad(const std::string& where, const std::string& what) { throw BadTemplate(where + ": " + what); }

bool one_of(const std::string& text, std::initializer_list<std::string_view> names) {
    return std::find(names.begin(), names.end(), text) != names.end();
}

// One object of the file. Each key must be read, so an unknown key is an error.
class Row {
public:
    Row(const JsonValue& value, std::string where) : value_(value), where_(std::move(where)) {
        if (value.kind != Kind::Object) bad(where_, "must be an object");
    }

    const std::string& where() const { return where_; }

    const JsonValue* find(const std::string& key) {
        seen_.insert(key);
        const auto it = value_.obj_val.find(key);
        return it == value_.obj_val.end() || it->second.kind == Kind::Null ? nullptr : &it->second;
    }

    const JsonValue& need(const std::string& key, Kind kind) {
        const JsonValue* v = find(key);
        if (!v || v->kind != kind) bad(where_, "'" + key + "' is missing or has the wrong type");
        return *v;
    }

    std::string text(const std::string& key, std::size_t limit, bool empty = true) {
        const std::string& s = need(key, Kind::String).str_val;
        if (s.size() > limit || (!empty && s.empty())) bad(where_, "'" + key + "' is empty or too long");
        if (std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20; })) {
            bad(where_, "'" + key + "' has a control character");
        }
        return s;
    }

    std::string choice(const std::string& key, std::initializer_list<std::string_view> names) {
        std::string s = text(key, 40);
        if (!one_of(s, names)) bad(where_, "'" + key + "' has an unknown value '" + s + "'");
        return s;
    }

    std::optional<double> number(const std::string& key, double low, double high) {
        const JsonValue* v = find(key);
        if (!v) return {};
        if (v->kind != Kind::Number || !(v->num_val >= low && v->num_val <= high)) {
            bad(where_, "'" + key + "' is not a number in its range");
        }
        return v->num_val;
    }

    std::optional<Vec2> point(const std::string& key, double limit) {
        const JsonValue* v = find(key);
        if (!v) return {};
        return to_point(*v, key, limit);
    }

    std::vector<Vec2> points(const std::string& key, std::size_t least) {
        const JsonValue* v = find(key);
        if (!v) return {};
        if (v->kind != Kind::Array || v->arr_val.size() < least || v->arr_val.size() > 400) {
            bad(where_, "'" + key + "' must be a list of " + std::to_string(least) + " to 400 points");
        }
        std::vector<Vec2> out;
        for (const JsonValue& p : v->arr_val) out.push_back(to_point(p, key, kMaxMm));
        return out;
    }

    const std::vector<JsonValue>& list(const std::string& key, std::size_t least, std::size_t most) {
        const auto& rows = need(key, Kind::Array).arr_val;
        if (rows.size() < least || rows.size() > most) bad(where_, "'" + key + "' has the wrong number of entries");
        return rows;
    }

    std::vector<std::string> names(const std::string& key, std::size_t least, std::size_t most) {
        std::vector<std::string> out;
        for (const JsonValue& v : list(key, least, most)) {
            if (v.kind != Kind::String || v.str_val.size() > 400) bad(where_, "'" + key + "' must hold text");
            out.push_back(v.str_val);
        }
        return out;
    }

    void finish() const {
        for (const auto& [key, value] : value_.obj_val) {
            if (!seen_.contains(key)) bad(where_, "unknown key '" + key + "'");
        }
    }

private:
    Vec2 to_point(const JsonValue& v, const std::string& key, double limit) const {
        if (v.kind != Kind::Array || v.arr_val.size() != 2) bad(where_, "'" + key + "' must be [x, y]");
        for (const JsonValue& c : v.arr_val) {
            if (c.kind != Kind::Number || !(std::abs(c.num_val) <= limit)) bad(where_, "'" + key + "' is out of range");
        }
        return {v.arr_val[0].num_val, v.arr_val[1].num_val};
    }

    const JsonValue& value_;
    std::string where_;
    std::set<std::string> seen_;
};

LayoutCitation read_citation(const JsonValue& value, const std::string& where) {
    Row row(value, where);
    LayoutCitation out;
    const double page = row.number("page", 1, 2000).value_or(0.0);
    if (page < 1.0 || page != std::floor(page)) bad(where, "'page' must be 1 or more");
    out.page = static_cast<int>(page);
    out.section = row.text("section", 1000);
    out.figure = row.text("figure", 1000);
    out.text = row.text("text", 1000);
    if (out.text.empty() && out.figure.empty()) bad(where, "a citation needs text or a figure");
    row.finish();
    return out;
}

std::vector<LayoutCitation> read_citations(Row& row) {
    std::vector<LayoutCitation> out;
    for (const JsonValue& v : row.list("citations", 1, 8)) out.push_back(read_citation(v, row.where() + ".citations"));
    return out;
}

LayoutTemplatePin read_pin(const JsonValue& value, const std::string& where) {
    Row row(value, where);
    LayoutTemplatePin pin;
    pin.number = row.text("number", 16, false);
    pin.name = row.text("name", 160, false);
    pin.function = row.choice("function", {"supply_in", "ground", "switch", "boot", "feedback", "output", "enable",
                                           "power_good", "crystal_in", "crystal_out", "amp_in", "supply_negative",
                                           "no_connect", "other"});
    pin.position_mm = row.point("position_mm", kMaxMm);
    pin.figure_xy = row.point("figure_xy", kMaxFigure);
    pin.citation = read_citation(row.need("citation", Kind::Object), where + ".citation");
    row.finish();
    return pin;
}

LayoutTemplatePart read_part(const JsonValue& value, const std::string& where) {
    Row row(value, where);
    LayoutTemplatePart part;
    part.id = row.text("id", 40, false);
    part.kind = row.choice("kind", {"capacitor", "resistor", "inductor", "diode", "transistor", "crystal"});
    part.role = row.text("role", 160);
    part.topology_basis = row.choice("topology_basis", {"role_definition", "cited_text", "user"});
    for (const JsonValue& v : row.list("terminals", 2, 8)) {
        Row t(v, where + ".terminals");
        LayoutTerminal terminal;
        terminal.node = t.text("node", 160, false);
        if (t.find("pad")) terminal.pad = t.text("pad", 16);
        t.finish();
        part.terminals.push_back(std::move(terminal));
    }
    part.near_pins = row.names("near_pins", 0, 64);
    part.position_mm = row.point("position_mm", kMaxMm);
    part.angle_deg = row.number("angle_deg", -360, 360);
    if (part.angle_deg && !part.position_mm) bad(where, "'angle_deg' needs 'position_mm'");
    part.max_distance_mm = row.number("max_distance_mm", 0.01, kMaxMm);
    part.figure_xy = row.point("figure_xy", kMaxFigure);
    if (row.find("side")) part.opposite_side = row.choice("side", {"same", "opposite"}) == "opposite";
    part.citations = read_citations(row);
    row.finish();
    return part;
}

LayoutCopperRule read_copper(const JsonValue& value, const std::string& where) {
    Row row(value, where);
    LayoutCopperRule rule;
    rule.type = row.choice("type", {"path", "thermal_vias", "pour", "keepout", "separation"});
    if (rule.type == "pour") {
        if (row.find("node")) rule.node = row.text("node", 160, false);
        if (row.find("layer")) rule.layer = row.choice("layer", {"same", "opposite", "inner"});
        rule.polygon_mm = row.points("polygon_mm", 3);
    } else if (rule.type == "keepout") {
        rule.polygon_mm = row.points("polygon_mm", 3);
        rule.blocks = row.names("blocks", 1, 3);
        for (const std::string& b : rule.blocks) {
            if (!one_of(b, {"parts", "tracks", "vias"})) bad(where, "'blocks' has an unknown value '" + b + "'");
        }
    } else {
        rule.node = row.text("node", 160, false);
    }
    if (rule.type == "path") {
        rule.style = row.choice("style", {"short_wide", "short", "kelvin"});
        rule.width_mm = row.number("width_mm", 0.01, kMaxMm);
    } else if (rule.type == "separation") {
        rule.from_node = row.text("from_node", 160, false);
        rule.min_mm = row.number("min_mm", 0.01, kMaxMm);
    } else if (rule.type == "thermal_vias") {
        rule.where = row.choice("where", {"under_pad", "around", "at_parts", "positions"});
        rule.drill_mm = row.number("drill_mm", 0.01, kMaxMm);
        rule.pitch_mm = row.number("pitch_mm", 0.01, kMaxMm);
        if (const auto n = row.number("count", 1, 400)) {
            if (*n != std::floor(*n)) bad(where, "'count' must be an integer");
            rule.count = static_cast<int>(*n);
        }
        rule.positions_mm = row.points("positions_mm", 1);
        if ((rule.where == "positions") == rule.positions_mm.empty()) {
            bad(where, "'positions_mm' is necessary only if 'where' is positions");
        }
    }
    rule.citations = read_citations(row);
    row.finish();
    return rule;
}

LayoutTemplate read_template(const JsonValue& value, const std::string& where) {
    Row row(value, where);
    LayoutTemplate t;
    t.mpn = row.text("mpn", 100, false);
    t.package = row.text("package", 60);
    t.device_kind = row.text("device_kind", 40);
    t.provider = row.choice("provider", {"local_pdf", "network_pdf", "user"});
    t.reviewed = row.need("reviewed", Kind::Bool).bool_val;
    (void)row.need("extractor_version", Kind::Number);
    t.unknown = row.names("unknown", 0, 1000);
    Row doc(row.need("document", Kind::Object), where + ".document");
    t.file = doc.text("file", 2000);
    t.title = doc.text("title", 2000);
    t.revision = doc.text("revision", 2000);
    t.sha256 = doc.text("sha256", 2000);
    t.source_url = doc.text("source_url", 2000);
    doc.finish();
    if (t.file.empty() && t.title.empty() && t.source_url.empty()) bad(where, "the document must name its source");
    if (const JsonValue* figure = row.find("figure")) t.figure = read_citation(*figure, where + ".figure");

    std::set<std::string> numbers, nodes, ids;
    int framed = 0;
    for (const JsonValue& v : row.list("pins", 2, 2000)) {
        t.pins.push_back(read_pin(v, where + ".pins[" + std::to_string(t.pins.size()) + "]"));
        if (!numbers.insert(t.pins.back().number).second) bad(where, "pin " + t.pins.back().number + " occurs two times");
        nodes.insert(t.pins.back().name);
        framed += t.pins.back().position_mm.has_value() ? 1 : 0;
    }
    for (const JsonValue& v : row.list("parts", 0, 64)) {
        const std::string at = where + ".parts[" + std::to_string(t.parts.size()) + "]";
        LayoutTemplatePart part = read_part(v, at);
        if (!ids.insert(part.id).second) bad(at, "the id occurs two times");
        for (const std::string& n : part.near_pins) {
            if (!numbers.contains(n)) bad(at, "'near_pins' has the unknown pin " + n);
        }
        if (part.position_mm && framed < 2) bad(at, "'position_mm' needs the positions of two pins");
        for (const LayoutTerminal& terminal : part.terminals) nodes.insert(terminal.node);
        t.parts.push_back(std::move(part));
    }
    for (const JsonValue& v : row.list("copper", 0, 64)) {
        const std::string at = where + ".copper[" + std::to_string(t.copper.size()) + "]";
        LayoutCopperRule rule = read_copper(v, at);
        for (const std::string* node : {&rule.node, &rule.from_node}) {
            if (!node->empty() && !nodes.contains(*node)) bad(at, "unknown node '" + *node + "'");
        }
        if ((!rule.polygon_mm.empty() || !rule.positions_mm.empty()) && framed < 2) {
            bad(at, "a position needs the positions of two pins");
        }
        t.copper.push_back(std::move(rule));
    }
    row.finish();
    return t;
}

Vec2 quarter_turn(Vec2 p, int deg) {
    switch (deg) {
        case 90: return {-p.y, p.x};
        case 180: return {-p.x, -p.y};
        case 270: return {p.y, -p.x};
        default: return p;
    }
}

// --- JSON of the report ---

void put_text(std::ostringstream& os, const std::string& s) {
    os << '"';
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') os << '\\' << c;
        else if (u < 0x20) os << "\\u00" << "01"[u >> 4] << "0123456789abcdef"[u & 0xF];
        else os << c;
    }
    os << '"';
}

void put_mm(std::ostringstream& os, double um) {
    const double mm = std::round(um) / 1000.0;
    os << (mm == 0.0 ? 0.0 : mm);
}

void put_opt(std::ostringstream& os, const std::optional<double>& v) {
    if (v) os << (*v == 0.0 ? 0.0 : *v);
    else os << "null";
}

void put_list(std::ostringstream& os, const std::vector<std::string>& rows) {
    os << '[';
    for (std::size_t i = 0; i < rows.size(); ++i) {
        os << (i ? "," : "");
        put_text(os, rows[i]);
    }
    os << ']';
}

void put_citations(std::ostringstream& os, const std::vector<LayoutCitation>& rows) {
    os << '[';
    for (std::size_t i = 0; i < rows.size(); ++i) {
        os << (i ? "," : "") << "{\"page\":" << rows[i].page << ",\"section\":";
        put_text(os, rows[i].section);
        os << ",\"figure\":";
        put_text(os, rows[i].figure);
        os << ",\"text\":";
        put_text(os, rows[i].text);
        os << '}';
    }
    os << ']';
}

}  // namespace

bool parse_layout_templates_json(std::string_view text, std::vector<LayoutTemplate>& out, std::string* error) {
    JsonValue root;
    std::string message;
    std::vector<LayoutTemplate> rows;
    try {
        if (!detail::StrictJsonParser(text).parse(root, message)) throw BadTemplate(message);
        Row row(root, "layout templates");
        if (row.text("kind", 60) != kLayoutTemplateKind) bad(row.where(), "'kind' must be " + std::string(kLayoutTemplateKind));
        if (row.need("schema_version", Kind::Number).num_val != kLayoutTemplateSchemaVersion) {
            bad(row.where(), "'schema_version' must be " + std::to_string(kLayoutTemplateSchemaVersion));
        }
        std::set<std::pair<std::string, std::string>> seen;
        for (const JsonValue& v : row.list("templates", 0, 10000)) {
            rows.push_back(read_template(v, "templates[" + std::to_string(rows.size()) + "]"));
            if (!seen.insert({rows.back().mpn, rows.back().package}).second) {
                bad(row.where(), rows.back().mpn + " occurs two times");
            }
        }
        row.finish();
    } catch (const BadTemplate& e) {
        if (error) *error = e.what();
        return false;
    }
    out = std::move(rows);
    return true;
}

Vec2 LayoutFrame::apply(Vec2 p) const { return quarter_turn(p - from, turn_deg) * scale + to; }

std::optional<LayoutFrame> fit_layout_frame(const std::vector<std::pair<Vec2, Vec2>>& pins, bool fixed_scale) {
    if (pins.size() < (fixed_scale ? 2U : 3U)) return {};
    Vec2 from{}, to{};
    for (const auto& [a, b] : pins) {
        from = from + a;
        to = to + b;
    }
    const double n = static_cast<double>(pins.size());
    from = from * (1.0 / n);
    to = to * (1.0 / n);
    double spread_from = 0.0, spread_to = 0.0;
    for (const auto& [a, b] : pins) {
        spread_from += dot(a - from, a - from);
        spread_to += dot(b - to, b - to);
    }
    if (spread_from < 1e-9 || spread_to < 1e-3) return {};

    struct Try {
        double error = 0.0;
        LayoutFrame frame;
    };
    std::vector<Try> tries;
    for (const int turn : {0, 90, 180, 270}) {
        Try t;
        t.frame = {turn, 1.0, from, to, 0.0};
        if (!fixed_scale) {
            double along = 0.0;
            for (const auto& [a, b] : pins) along += dot(quarter_turn(a - from, turn), b - to);
            t.frame.scale = along / spread_from;
            if (t.frame.scale <= 0.0) continue;
        }
        for (const auto& [a, b] : pins) {
            const double d = norm(t.frame.apply(a) - b);
            t.error += d * d;
            t.frame.error_um = std::max(t.frame.error_um, d);
        }
        tries.push_back(t);
    }
    std::stable_sort(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.error < b.error; });
    if (tries.empty()) return {};
    // A label is beside its pad, so a figure can differ by a part of the pin spread. A position with a unit cannot.
    const double limit = fixed_scale ? n * 300.0 * 300.0 : 0.35 * spread_to;
    if (tries[0].error > limit) return {};
    if (tries.size() > 1 && tries[1].error < 2.0 * tries[0].error + 1e-3 * spread_to) return {};
    return tries[0].frame;
}

const char* layout_match_state_name(LayoutMatchState state) {
    switch (state) {
        case LayoutMatchState::Matched: return "matched";
        case LayoutMatchState::Partial: return "partial";
        case LayoutMatchState::Ambiguous: return "ambiguous";
        case LayoutMatchState::PinMismatch: break;
    }
    return "pin_mismatch";
}

std::string LayoutPlacementReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(10) << "{\"released\":" << (released ? "true" : "false") << ",\"stopped\":";
    put_text(os, stopped);
    if (!release_reason.empty()) {
        os << ",\"release_reason\":";
        put_text(os, release_reason);
    }
    os << ",\"ics\":[";
    for (std::size_t m = 0; m < matches.size(); ++m) {
        const LayoutIcMatch& match = matches[m];
        os << (m ? "," : "") << "{\"ref\":";
        put_text(os, match.ic_ref);
        os << ",\"state\":\"" << layout_match_state_name(match.state) << "\",\"reason\":";
        put_text(os, match.reason);
        if (match.source) {
            const LayoutTemplate& t = *match.source;
            os << ",\"template\":{\"mpn\":";
            put_text(os, t.mpn);
            os << ",\"package\":";
            put_text(os, t.package);
            os << ",\"provider\":";
            put_text(os, t.provider);
            os << ",\"reviewed\":" << (t.reviewed ? "true" : "false") << ",\"file\":";
            put_text(os, t.file);
            os << ",\"title\":";
            put_text(os, t.title);
            os << ",\"revision\":";
            put_text(os, t.revision);
            os << ",\"sha256\":";
            put_text(os, t.sha256);
            os << ",\"source_url\":";
            put_text(os, t.source_url);
            os << ",\"figure\":";
            if (t.figure) put_citations(os, {*t.figure});
            else os << "[]";
            os << ",\"unknown\":";
            put_list(os, t.unknown);
            os << '}';
        }
        os << ",\"nets\":{";
        bool first = true;
        for (const auto& [node, net] : match.nets) {
            os << (first ? "" : ",");
            put_text(os, node);
            os << ':';
            put_text(os, net);
            first = false;
        }
        os << "},\"parts\":[";
        for (std::size_t i = 0; i < match.parts.size(); ++i) {
            const LayoutPartMatch& row = match.parts[i];
            os << (i ? "," : "") << "{\"id\":";
            put_text(os, row.id);
            os << ",\"role\":";
            put_text(os, row.role);
            os << ",\"matched\":" << (row.ref.empty() ? "false" : "true") << ",\"ref\":";
            put_text(os, row.ref);
            os << ",\"alternatives\":" << row.alternatives << ",\"reason\":";
            put_text(os, row.reason);
            os << ",\"citations\":";
            put_citations(os, match.source ? match.source->parts[i].citations : std::vector<LayoutCitation>{});
            for (const LayoutPartResult& r : parts) {
                if (r.target.ic_ref != match.ic_ref || r.target.part_id != row.id) continue;
                os << ",\"placement\":{\"basis\":\"" << (r.target.exact ? "position" : "relative") << "\",\"placed\":"
                   << (r.placed ? "true" : "false") << ",\"fixed\":" << (r.fixed ? "true" : "false") << ",\"side_met\":"
                   << (r.side_met ? "true" : "false") << ",\"deviation_mm\":";
                if (r.target.exact) put_mm(os, r.deviation_um);
                else os << "null";
                os << ",\"turn_error_deg\":";
                put_opt(os, r.turn_error_deg);
                os << ",\"direction_error_deg\":";
                put_opt(os, r.direction_error_deg);
                os << ",\"limit_mm\":";
                if (r.target.limit_um) put_mm(os, *r.target.limit_um);
                else os << "null";
                os << ",\"met\":";
                if (r.measurable) os << (r.met ? "true" : "false");
                else os << "null";
                os << ",\"distances\":[";
                for (std::size_t k = 0; k < r.pulls.size(); ++k) {
                    os << (k ? "," : "") << "{\"net\":";
                    put_text(os, r.pulls[k].net);
                    os << ",\"to\":";
                    put_text(os, r.pulls[k].anchor_ref);
                    os << ",\"mm\":";
                    put_mm(os, r.pulls[k].distance_um);
                    os << '}';
                }
                os << "],\"constraints\":";
                put_list(os, r.constraints);
                os << '}';
            }
            os << '}';
        }
        os << "],\"notes\":";
        put_list(os, match.notes);
        os << '}';
    }
    os << "]}";
    return os.str();
}

std::string layout_placement_messages(const LayoutPlacementReport& report) {
    using detail::single_line;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3);
    if (report.matches.empty()) os << "datasheet layout: no IC of the board has a template\n";
    for (const LayoutIcMatch& match : report.matches) {
        os << "datasheet layout " << single_line(match.ic_ref) << ": " << layout_match_state_name(match.state);
        if (match.source) {
            const auto found = std::count_if(match.parts.begin(), match.parts.end(),
                                             [](const LayoutPartMatch& p) { return !p.ref.empty(); });
            os << ", " << single_line(match.source->mpn) << ", " << found << " of " << match.parts.size() << " parts";
        }
        if (!match.reason.empty() && !match.source) os << ". " << single_line(match.reason);
        os << "\n";
        for (const LayoutPartMatch& part : match.parts) {
            if (part.ref.empty()) os << "  " << single_line(part.id) << " (" << single_line(part.role) << "): " << single_line(part.reason) << "\n";
        }
        for (const LayoutPartResult& r : report.parts) {
            if (r.target.ic_ref != match.ic_ref || (r.placed && r.side_met && (r.met || !r.measurable))) continue;
            os << "  " << single_line(r.target.part_ref) << ": ";
            if (r.target.exact) os << r.deviation_um / 1000.0 << " mm from the position of the source";
            else os << "not as the source asks";
            for (const std::string& why : r.constraints) os << ". " << single_line(why);
            os << "\n";
        }
    }
    if (!report.stopped.empty()) os << "datasheet layout: not used, because the placer stopped: " << single_line(report.stopped) << "\n";
    if (!report.release_reason.empty()) os << "datasheet layout: released, " << single_line(report.release_reason) << "\n";
    else if (report.released) os << "datasheet layout: released, because the other parts then have more legal positions\n";
    return os.str();
}

}  // namespace kr
