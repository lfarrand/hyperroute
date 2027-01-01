// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_design_intent_contract.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"
#include "kr/checkpoint.hpp"

#include <charconv>
#include <fstream>
#include <sstream>

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::ai_design {
namespace {
using J = detail::JsonValue;
using std::string;
using std::to_string;
enum class Kind { Exact, Maximum, Safety, Zone, Function, Minimum, Polarity, Window, Derated };
struct Spec {
    const char* name;
    Kind kind;
};
constexpr Spec specs[] = {{"voltage_mv", Kind::Exact},        {"max_ripple_mv", Kind::Maximum},
                          {"max_ir_drop_mv", Kind::Maximum},  {"max_current_ma", Kind::Maximum},
                          {"min_creepage_nm", Kind::Safety},  {"min_clearance_nm", Kind::Safety},
                          {"max_junction_mc", Kind::Maximum}, {"max_case_mc", Kind::Maximum},
                          {"max_ambient_mc", Kind::Maximum},  {"keepout", Kind::Zone},
                          {"quiet_analog", Kind::Zone},       {"pinmux", Kind::Function},
                          {"min_sequence_us", Kind::Minimum}, {"boot_polarity", Kind::Polarity},
                          {"voltage_window_mv", Kind::Window}, {"derated_current_ma", Kind::Derated}};
static_assert(std::size(specs) == static_cast<unsigned>(Metric::DeratedCurrentMa) + 1);

void require(bool ok, const string& field) {
    if (!ok) throw std::invalid_argument("invalid .hrintent.json " + field);
}

bool token(std::string_view s) {
    return !s.empty() &&
           s.find_first_not_of(
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:+/@#()-") == s.npos;
}
const J& field(const J& j, const char* key) {
    auto it = j.obj_val.find(key);
    require(it != j.obj_val.end(), key);
    return it->second;
}
const string& name(const J& j) {
    require(token(j.str_val), "identifier");
    return j.str_val;
}
std::set<string> names(const J& j) {
    std::set<string> result;
    for (const auto& v : j.arr_val)
        require(result.insert(name(v)).second, "duplicate member");
    require(!result.empty(), "empty set");
    return result;
}
std::int64_t positive(const J& v) {
    require(v.is_int && v.int_val > 0, "positive integer limit");
    return v.int_val;
}

bool bounded(PointNm p) {
    // The determinant fits signed 64 bits for a two-metre design window.
    constexpr auto n = 1'000'000'000;
    return p.x >= -n && p.x <= n && p.y >= -n && p.y <= n;
}
int side(PointNm a, PointNm b, PointNm c) {
    auto cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    return (cross > 0) - (cross < 0);
}
bool on(PointNm a, PointNm b, PointNm p) {
    return !side(a, b, p) && std::min(a.x, b.x) <= p.x && p.x <= std::max(a.x, b.x) &&
           std::min(a.y, b.y) <= p.y && p.y <= std::max(a.y, b.y);
}
bool intersects(PointNm a, PointNm b, PointNm c, PointNm d) {
    return on(a, b, c) || on(a, b, d) || on(c, d, a) || on(c, d, b) ||
           (side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0);
}
std::vector<PointNm> outline(const std::vector<PointNm>& p) {
    if (p.size() != 2) return p;
    auto a = p.front(), b = p.back();
    return {a, {b.x, a.y}, b, {a.x, b.y}};
}
void validate_polygon(const std::vector<PointNm>& points) {
    require(points.size() >= 2 && points.size() <= 1024, "polygon size");
    auto p = outline(points);
    auto n = p.size();
    for (size_t i = 0; i < n; ++i) {
        auto a = p[i], b = p[(i + 1) % n];
        require(side(a, b, p[(i + 2) % n]) != 0, "degenerate corner");
        for (size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j + 1 == n) continue;
            require(!intersects(a, b, p[j], p[(j + 1) % n]), "self-intersection");
        }
    }
}
bool touches(const std::vector<PointNm>& p, PointNm from, PointNm to) {
    bool inside = false;
    auto a = p.back();
    for (auto b : p) {
        if (intersects(a, b, from, to)) return true;
        if ((a.y > from.y) != (b.y > from.y) && (side(a, b, from) > 0) == (b.y > a.y)) inside = !inside;
        a = b;
    }
    return inside;
}

Requirement decode(const J& j) {
    Requirement r;
    r.id = name(field(j, "id"));
    r.object = name(field(j, "object"));
    const auto& key = name(field(j, "metric"));
    auto it = std::find_if(std::begin(specs), std::end(specs), [&](Spec s) { return s.name == key; });
    require(it != std::end(specs), "metric");
    r.metric = static_cast<Metric>(it - specs);
    size_t count = 4;
    if (it->kind == Kind::Zone) {
        count = 6;
        r.excluded_nets = names(field(j, "excluded_nets"));
        r.layers = names(field(j, "layers"));
        for (const auto& pair : field(j, "polygon_nm").arr_val) {
            const auto& xy = pair.arr_val;
            require(xy.size() == 2 && xy[0].is_int && xy[1].is_int, "coordinate");
            PointNm p{xy[0].int_val, xy[1].int_val};
            require(bounded(p), "coordinate range");
            r.polygon_nm.push_back(p);
        }
        validate_polygon(r.polygon_nm);
    } else if (it->kind == Kind::Function || it->kind == Kind::Polarity) {
        r.expected = name(field(j, "expected"));
        require(it->kind == Kind::Function || r.expected == "high" || r.expected == "low",
                "boot polarity");
    } else {
        r.limit = positive(field(j, "limit"));
        if (it->kind == Kind::Window) {
            count = 5;
            r.upper_mv = positive(field(j, "upper_mv"));
            require(r.upper_mv > r.limit, "voltage window");
        } else if (it->kind == Kind::Derated) {
            count = 5;
            r.percent = positive(field(j, "percent"));
            require(r.percent <= 100, "current percentage");
        } else if (it->kind == Kind::Safety) {
            count = 6;
            r.standard = name(field(j, "standard"));
            r.working_mv = positive(field(j, "working_mv"));
        }
    }
    require(j.obj_val.size() == count, "unexpected field");
    return r;
}

string quote(const string& token_value) {
    return "\"" + token_value + "\"";
}
string array(const std::set<string>& values) {
    string out = "[";
    for (const auto& s : values)
        out += (out.size() > 1 ? "," : "") + quote(s);
    return out + "]";
}
string encode(const Requirement& r) {
    string out = "{";
    if (!r.layers.empty()) out += "\"excluded_nets\":" + array(r.excluded_nets) + ",";
    if (!r.expected.empty()) out += "\"expected\":" + quote(r.expected) + ",";
    out += "\"id\":" + quote(r.id);
    if (!r.layers.empty()) out += ",\"layers\":" + array(r.layers);
    if (r.limit) out += ",\"limit\":" + to_string(r.limit);
    out += ",\"metric\":" + quote(specs[static_cast<unsigned>(r.metric)].name) +
           ",\"object\":" + quote(r.object);
    if (r.percent) out += ",\"percent\":" + to_string(r.percent);
    if (r.upper_mv) out += ",\"upper_mv\":" + to_string(r.upper_mv);
    if (!r.polygon_nm.empty()) {
        out += ",\"polygon_nm\":[";
        for (auto p : r.polygon_nm)
            out += "[" + to_string(p.x) + "," + to_string(p.y) + "],";
        out.back() = ']';
    }
    if (r.working_mv)
        out += ",\"standard\":" + quote(r.standard) + ",\"working_mv\":" + to_string(r.working_mv);
    return out + "}";
}
} // namespace

IntentContract IntentContract::parse(std::string_view json) {
    J root;
    string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    require(root.obj_val.size() == 2 && positive(field(root, "schema_version")) == schema_version,
            "schema");
    IntentContract c;
    for (auto& item : field(root, "requirements").arr_val) {
        auto r = decode(item);
        require(c.pins_.emplace(r.id, r).second, "duplicate id");
    }
    require(!c.pins_.empty(), "no requirements");
    return c;
}
string IntentContract::json() const {
    require(!pins_.empty(), "no requirements");
    string s = "{\"requirements\":[\n";
    for (auto& [id, r] : pins_)
        s += "  " + encode(r) + ",\n";
    s.resize(s.size() - 2);
    return s + "\n],\"schema_version\":1}\n";
}
IntentContract IntentContract::author(std::string_view output) {
    // A grammar cannot enforce uniqueness, bounded arithmetic or simple polygons.
    return parse(output);
}
string IntentContract::gbnf() {
    string grammar = R"gb(root ::= "{\"requirements\":[" pin ("," pin)* "],\"schema_version\":1}"
token ::= "\"" [a-zA-Z0-9_.:+/@#()-]+ "\""
names ::= "[" token ("," token)* "]"
pos ::= [1-9] [0-9]*
coord ::= "-"? ("0" | pos)
point ::= "[" coord "," coord "]"
pin ::= )gb";
    for (const auto& s : specs) {
        if (&s != specs) grammar += " | ";
        grammar += R"gb("{" )gb";
        if (s.kind == Kind::Zone) grammar += R"gb("\"excluded_nets\":" names "," )gb";
        if (s.kind == Kind::Function) grammar += R"gb("\"expected\":" token "," )gb";
        if (s.kind == Kind::Polarity) grammar += R"gb("\"expected\":" ("\"high\"" | "\"low\"") "," )gb";
        grammar += R"gb("\"id\":" token )gb";
        if (s.kind == Kind::Zone)
            grammar += R"gb(",\"layers\":" names )gb";
        else if (s.kind != Kind::Function && s.kind != Kind::Polarity)
            grammar += R"gb(",\"limit\":" pos )gb";
        grammar += R"gb(",\"metric\":\")gb" + string(s.name) + R"gb(\",\"object\":" token )gb";
        if (s.kind == Kind::Window) grammar += R"gb(",\"upper_mv\":" pos )gb";
        if (s.kind == Kind::Derated) grammar += R"gb(",\"percent\":" pos )gb";
        if (s.kind == Kind::Zone) grammar += R"gb(",\"polygon_nm\":[" point ("," point)+ "]" )gb";
        if (s.kind == Kind::Safety) grammar += R"gb(",\"standard\":" token ",\"working_mv\":" pos )gb";
        grammar += "\"}\"";
    }
    return grammar + "\n";
}

IntentContract IntentContract::load(const std::filesystem::path& directory) {
    std::ifstream file(directory / intent_filename, std::ios::binary);
    require(file.is_open(), "cannot open file");
    std::ostringstream data;
    data << file.rdbuf();
    require(data.good() && !file.bad(), "cannot read file");
    return parse(data.str());
}

void IntentContract::append_to(const std::filesystem::path& directory) const {
    const auto path = directory / intent_filename;
    IntentContract next;
    if (std::filesystem::exists(path)) next = load(directory);
    for (const auto& [id, pin] : pins_)
        require(next.pins_.emplace(id, pin).second, "duplicate id");
    string error;
    if (!write_file_atomic(path, next.json(), &error)) throw std::runtime_error(error);
}

IntentContract IntentContract::card(const Requirement& r) {
    require(static_cast<unsigned>(r.metric) < std::size(specs), "metric");
    IntentContract c;
    c.pins_.emplace(r.id, r);
    require(parse(c.json()).pins() == c.pins(), "card fields");
    return c;
}

IntentContract IntentContract::english(std::string_view id, std::string_view sentence,
                                        const Generator& generate) {
    // Match the complete sentence. Do not infer units or fill absent limits.
    Requirement r;
    r.id = id;
    std::istringstream input{string(sentence)};
    input.imbue(std::locale::classic());
    auto word = [&]() {
        string w;
        require(bool(input >> w), "incomplete sentence");
        return w;
    };
    auto expect = [&](const char* w) { require(word() == w, "word or unit"); };
    auto number = [&]() {
        std::int64_t value;
        const auto term = word();
        const auto end = term.data() + term.size();
        auto parsed = std::from_chars(term.data(), end, value);
        require(parsed.ec == std::errc{} && parsed.ptr == end, "integer");
        return value;
    };
    expect("Keep");
    r.object = word();
    const auto subject = word();
    if (subject == "pinmux" || subject == "boot") {
        r.metric = subject == "pinmux" ? Metric::Pinmux : Metric::BootPolarity;
        expect("at");
        r.expected = word();
        require(r.metric != Metric::Pinmux ||
                (r.expected.front() >= 'A' && r.expected.front() <= 'Z' &&
                 r.expected.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == string::npos),
                "pin function");
    } else if (subject == "outside") {
        const auto zone = word();
        require(zone == "RF" || zone == "analog", "zone");
        r.metric = zone == "RF" ? Metric::Keepout : Metric::QuietAnalog;
        r.excluded_nets.insert(r.object);
        r.object = word();
        expect("on");
        r.layers.insert(word());
        expect("from");
        r.polygon_nm.push_back({number(), number()});
        expect("to");
        r.polygon_nm.push_back({number(), number()});
        expect("nm");
    } else if (subject == "voltage") {
        expect("between");
        r.metric = Metric::VoltageWindowMv;
        r.limit = number();
        expect("and");
        r.upper_mv = number();
        expect("mV");
    } else if (subject == "creepage" || subject == "clearance") {
        r.metric = subject == "creepage" ? Metric::MinCreepageNm : Metric::MinClearanceNm;
        expect("at");
        expect("least");
        r.limit = number();
        expect("nm");
        expect("per");
        r.standard = word();
        expect("at");
        r.working_mv = number();
        expect("mV");
    } else if (subject == "delay") {
        r.metric = Metric::MinSequenceUs;
        expect("at");
        expect("least");
        r.limit = number();
        expect("us");
    } else {
        expect("at");
        expect("most");
        r.limit = number();
        if (subject == "current") {
            r.metric = Metric::MaxCurrentMa;
            expect("mA");
            if (!(input >> std::ws).eof()) {
                expect("at");
                r.metric = Metric::DeratedCurrentMa;
                r.percent = number();
                expect("percent");
            }
        } else if (subject == "ripple" || subject == "drop") {
            r.metric = subject == "ripple" ? Metric::MaxRippleMv : Metric::MaxIrDropMv;
            expect("mV");
        } else {
            require(subject == "junction" || subject == "case" || subject == "ambient", "subject");
            r.metric = subject == "junction" ? Metric::MaxJunctionMc :
                       subject == "case" ? Metric::MaxCaseMc : Metric::MaxAmbientMc;
            expect("mC");
        }
    }
    require((input >> std::ws).eof(), "extra words");
    auto result = card(r);
    if (generate) {
        const auto draft = generate(string(id) + ": " + string(sentence), gbnf());
        require(author(draft).pins() == result.pins(), "generated requirement mismatch");
    }
    return result;
}

bool Anchor::valid() const {
    return token(layer) && (!net.empty() || !refdes.empty()) && (net.empty() || token(net)) &&
           (refdes.empty() || token(refdes));
}
string Revision::board_sha256() const {
    require(!board.empty(), "missing board");
    return input_sha256(board);
}
string Revision::digest() const {
    auto hashes = board_sha256() + input_sha256(schematic) + input_sha256(firmware);
    if (!insulation.empty()) hashes += input_sha256(insulation);
    return input_sha256(hashes);
}
std::optional<GhostFix> CopyChecks::verify(const Revision& rev, std::string_view id,
                                           const std::function<bool(const Revision&)>& resolved) const {
    if (!propose || !drc || !resolved) return {};
    Revision copy = rev;
    auto handle = propose(id, copy.board);
    if (!token(handle) || copy.board.empty() || copy.board == rev.board || drc(copy) != 0u ||
        !resolved(copy))
        return {};
    return GhostFix{handle, rev.board_sha256(), copy.board_sha256(), true};
}

namespace {
IntentResult assess(const Requirement& r, const Reading& sample, const string& revision) {
    auto spec = specs[static_cast<unsigned>(r.metric)];
    IntentResult result;
    Anchor at = sample.anchor;
    string measured, limit;
    bool passed = false;
    if (spec.kind == Kind::Zone) {
        if (sample.contacts && !sample.copper) {
            measured = to_string(*sample.contacts);
            limit = "0";
            passed = *sample.contacts == 0;
        } else if (sample.copper && !sample.contacts) {
            auto p = outline(r.polygon_nm);
            size_t violations = 0;
            bool complete = true;
            for (const auto& span : *sample.copper) {
                const auto& a = span.anchor;
                if (!a.valid() || a.net.empty() || !bounded(span.start_nm) || !bounded(span.end_nm)) {
                    complete = false;
                    continue;
                }
                if (!r.layers.contains(a.layer) || !r.excluded_nets.contains(a.net) ||
                    !touches(p, span.start_nm, span.end_nm))
                    continue;
                auto key = [](const Anchor& v) {
                    return std::tie(v.layer, v.net, v.refdes, v.x_um, v.y_um);
                };
                if (!violations || key(a) < key(at)) at = a;
                ++violations;
            }
            if (violations || complete) {
                measured = to_string(violations);
                limit = "0";
                passed = violations == 0;
            }
        }
    } else if (at.valid()) {
        // A reading for an unrelated rail or component cannot certify this pin.
        const bool rail = r.metric <= Metric::MaxCurrentMa || spec.kind == Kind::Window ||
                          spec.kind == Kind::Derated;
        const bool thermal = r.metric >= Metric::MaxJunctionMc && r.metric <= Metric::MaxAmbientMc;
        if (spec.kind == Kind::Function || spec.kind == Kind::Polarity) {
            if (token(sample.state) &&
                (spec.kind != Kind::Polarity || sample.state == "high" || sample.state == "low")) {
                measured = sample.state;
                limit = r.expected;
                passed = measured == limit;
            }
        } else if (sample.value) {
            auto v = *sample.value;
            const bool matches = (!rail || at.net == r.object) && (!thermal || at.refdes == r.object);
            const bool plausible =
                thermal ? v >= -273150
                        : v >= 0 || r.metric == Metric::MinSequenceUs || r.metric == Metric::VoltageMv ||
                              spec.kind == Kind::Window;
            if (matches && plausible) {
                measured = to_string(v);
                limit = to_string(r.limit);
                if (spec.kind == Kind::Window) {
                    limit += ".." + to_string(r.upper_mv);
                    passed = v >= r.limit && v <= r.upper_mv;
                } else if (spec.kind == Kind::Derated) {
                    const auto max_ma = r.limit / 100 * r.percent + r.limit % 100 * r.percent / 100;
                    limit = to_string(max_ma);
                    passed = v <= max_ma;
                } else if (spec.kind == Kind::Exact)
                    passed = v == r.limit;
                else if (spec.kind == Kind::Maximum)
                    passed = v <= r.limit;
                else
                    passed = v >= r.limit;
            }
        }
    }
    if (!measured.empty()) {
        result.measured = measured;
        result.required = limit;
        result.assessment = passed ? Assessment::Pass : Assessment::Drift;
        if (!passed) result.pill = DriftPill{r.id, r.object, spec.name, measured, limit, at, {}};
    }
    if (measured.empty())
        result.reason = sample.reason.empty() ? "Missing or invalid solver input." : sample.reason;
    result.verification_sha256 =
        input_sha256(revision + encode(r) + "\n" + measured + "\n" + at.layer + "\n" + at.refdes +
                     "\n" + at.net + "\n" + to_string(at.x_um) + "\n" + to_string(at.y_um));
    return result;
}
} // namespace

IntentReport check_intent(const IntentContract& c, const Revision& rev, const MeasureIntent& measure,
                          const CopyChecks& copies) {
    require(!c.pins().empty(), "no requirements");
    IntentReport out;
    auto digest = rev.digest();
    for (auto& [id, r] : c.pins()) {
        auto result = assess(r, measure ? measure(rev, r) : Reading{}, digest);
        if (result.pill) {
            result.pill->fix = copies.verify(rev, id, [&](const Revision& copy) {
                return assess(r, measure(copy, r), copy.digest()).assessment == Assessment::Pass;
            });
        }
        out.emplace(id, std::move(result));
    }
    return out;
}

std::vector<EcoChange> eco_changelog(const EcoRevision& a, const EcoRevision& b,
                                     const MeasureIntent& measure) {
    auto before = check_intent(a.contract, a.revision, measure);
    auto after = check_intent(b.contract, b.revision, measure);
    std::vector<EcoChange> changes;
    auto link = [&](EcoChange& entry, const string& id) {
        auto& pair = entry.verification[id];
        if (before.contains(id)) pair.first = before.at(id).verification_sha256;
        if (after.contains(id)) pair.second = after.at(id).verification_sha256;
    };
    auto diff = [&](const string& domain, const auto& old_map, const auto& new_map,
                    const string& old_bytes, const string& new_bytes) {
        std::set<string> keys;
        for (auto& [key, v] : old_map)
            keys.insert(key);
        for (auto& [key, v] : new_map)
            keys.insert(key);
        const auto start = changes.size();
        for (auto& key : keys) {
            bool had = old_map.contains(key), has = new_map.contains(key);
            if (had && has && old_map.at(key) == new_map.at(key)) continue;
            EcoChange change{domain,
                             key,
                             had ? old_map.at(key).fingerprint : "",
                             has ? new_map.at(key).fingerprint : "",
                             {}};
            std::set<string> subjects{key};
            auto collect = [&](const EcoObject& v) {
                subjects.insert(v.subjects.begin(), v.subjects.end());
            };
            if (had) collect(old_map.at(key));
            if (has) collect(new_map.at(key));
            auto govern = [&](const IntentContract& c) {
                for (auto& [id, r] : c.pins()) {
                    if (subjects.contains(r.object) ||
                        std::any_of(r.excluded_nets.begin(), r.excluded_nets.end(),
                                    [&](auto& net) { return subjects.contains(net); }))
                        link(change, id);
                }
            };
            govern(a.contract);
            govern(b.contract);
            changes.push_back(std::move(change));
        }
        // Preserve an unscoped edit even when no object diff was supplied.
        if (changes.size() == start && old_bytes != new_bytes) {
            EcoChange change{domain, "*", input_sha256(old_bytes), input_sha256(new_bytes), {}};
            for (auto& [id, v] : before)
                link(change, id);
            for (auto& [id, v] : after)
                link(change, id);
            changes.push_back(std::move(change));
        }
    };
    diff("layout", a.layout, b.layout, a.revision.board, b.revision.board);
    diff("schematic", a.schematic, b.schematic, a.revision.schematic, b.revision.schematic);
    diff("firmware", a.firmware, b.firmware, a.revision.firmware, b.revision.firmware);
    std::set<string> ids;
    for (auto& [id, v] : before)
        ids.insert(id);
    for (auto& [id, v] : after)
        ids.insert(id);
    for (auto& id : ids) {
        auto pin = [&](const IntentContract& c) {
            return c.pins().contains(id) ? encode(c.pins().at(id)) : "";
        };
        EcoChange change{"contract", id, pin(a.contract), pin(b.contract), {}};
        if (change.before != change.after) {
            link(change, id);
            changes.push_back(std::move(change));
        }
    }
    return changes;
}
} // namespace kr::ai_design
