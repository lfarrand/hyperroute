// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_cut_list.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace kr {
namespace {

using Value = detail::JsonValue;
using Kind = Value::Kind;
using Object = std::map<std::string, Value>;
using Length = long long;

Value parse(std::string_view input, const std::string& name) {
    Value value;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(value, error))
        throw std::invalid_argument(name + ": " + error);
    return value;
}

const Object& object(const Value& value, std::string_view name,
                     std::initializer_list<std::string_view> fields = {}) {
    if (value.kind != Kind::Object) throw std::invalid_argument("Expected an object for " + std::string(name));
    if (fields.size()) {
        for (const auto& [key, item] : value.obj_val)
            if (std::find(fields.begin(), fields.end(), key) == fields.end())
                throw std::invalid_argument("Unknown field " + key + " in " + std::string(name));
    }
    return value.obj_val;
}

const Value& get(const Object& obj, std::string_view key, std::string_view where) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) throw std::invalid_argument("Missing " + std::string(key) + " in " + std::string(where));
    return it->second;
}

// Keep identifiers and source references on one line in both formats.
void check_text(const std::string& text, const std::string& where) {
    if (text.empty() || text.front() == ' ' || text.back() == ' ' ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::invalid_argument("Invalid text in " + where);
}

std::string text(const Value& value, const std::string& where) {
    if (value.kind != Kind::String) throw std::invalid_argument("Expected text in " + where);
    check_text(value.str_val, where);
    return value.str_val;
}

std::string field(const Object& obj, const std::string& key, const std::string& where) {
    return text(get(obj, key, where), where + "." + key);
}

Length dimension(const Object& obj, const std::string& key, const std::string& where) {
    const auto& value = get(obj, key, where);
    if (!value.is_int || value.int_val < 0)
        throw std::invalid_argument("Expected a nonnegative integer for " + where + "." + key);
    return value.int_val;
}

Length add(Length a, Length b) {
    if (b > std::numeric_limits<Length>::max() - a)
        throw std::overflow_error("Harness length exceeds the integer limit");
    return a + b;
}

struct Edge {
    std::string a, b;
    Length length;
};

struct End {
    std::string node, part;
    bool splice;
    std::size_t uses = 0;
};

struct Finish {
    std::string id, source;
    Length strip, crimp;
};

Finish finish(const Value& value, const std::string& where) {
    const auto& obj = object(value, where, {"id", "source", "strip", "crimp"});
    return {field(obj, "id", where), field(obj, "source", where),
            dimension(obj, "strip", where), dimension(obj, "crimp", where)};
}

struct Cut {
    std::string wire, type, loop_source;
    std::size_t index;
    Finish from, to;
    std::vector<std::string> path;
    Length loop, run, length;
};

struct Bundle {
    std::string units;
    std::map<std::string, Edge> edges;
    std::map<std::string, End> ends;
    std::vector<Cut> cuts;
    std::map<std::string, Length> stock, terminals, splices;

    void read_ends(const Object& entries, const Object& pins) {
        for (const auto& [id, value] : entries) {
            check_text(id, "ends");
            const auto& obj = object(value, id, {"node", "part", "net", "splice"});
            const bool splice = obj.contains("splice");
            if (splice) {
                // A shared splice must be an explicit module pin in the checked cable.
                if (obj.contains("part") || obj.contains("net"))
                    throw std::invalid_argument("Unexpected terminal data at splice " + id);
                if (pins.contains(id)) {
                    const auto& pin = object(pins.at(id), id);
                    if (pin.contains("absent") || pin.contains("instance") || pin.contains("net"))
                        throw std::invalid_argument("Expected a module pin for splice " + id);
                }
            } else {
                const auto& pin = object(get(pins, id, "checked terminals"), id);
                const auto& net = get(obj, "net", id);
                if (pin.contains("absent")) throw std::invalid_argument("Absent terminal " + id);
                if (pin.contains("instance")) {
                    const auto& checked = get(pin, "net", id);
                    if (!id.starts_with(field(pin, "instance", id) + ".") || checked.kind != net.kind ||
                        (net.kind != Kind::Null && text(net, id) != text(checked, id)))
                        throw std::invalid_argument("Wrong local net for " + id);
                } else if (pin.contains("net") || net.kind != Kind::Null) {
                    throw std::invalid_argument("Unexpected net for module pin " + id);
                }
            }
            ends.emplace(id, End{field(obj, "node", id), field(obj, splice ? "splice" : "part", id), splice});
        }
    }

    End& use(const std::string& id) {
        if (!ends.contains(id)) throw std::invalid_argument("Unmapped end " + id);
        auto& end = ends.at(id);
        ++end.uses;
        if (!end.splice) ++terminals[end.part];
        else if (end.uses == 1) ++splices[end.part];
        return end;
    }

    void wire(const std::string& id, const Value& segments, const Value& checked, const Object& pins) {
        const auto& pair = object(checked, id, {"from", "to"});
        std::string previous = field(pair, "from", id);
        const auto target = field(pair, "to", id);
        if (segments.kind != Kind::Array || segments.arr_val.empty() || previous == target ||
            !pins.contains(previous) || !pins.contains(target))
            throw std::invalid_argument("Invalid wire or empty segment list for " + id);

        // A physical branch can carry many wires. Start a new walk for each conductor.
        std::set<std::string> visited;
        for (std::size_t i = 0; i < segments.arr_val.size(); ++i) {
            const auto where = id + " segment " + std::to_string(i + 1);
            const auto& obj = object(segments.arr_val[i], where, {"type", "from", "to", "path", "loop", "loop_source"});
            Cut cut{id, field(obj, "type", where), field(obj, "loop_source", where), i + 1,
                    finish(get(obj, "from", where), where + " from"),
                    finish(get(obj, "to", where), where + " to"), {}, dimension(obj, "loop", where), 0, 0};
            const auto& start = use(cut.from.id);
            const auto& stop = use(cut.to.id);
            const bool last = i + 1 == segments.arr_val.size();
            const bool inline_splice = stop.splice && !pins.contains(cut.to.id);
            if (cut.from.id != previous || (last ? cut.to.id != target : !inline_splice))
                throw std::invalid_argument("Wire endpoints or splice do not match at " + where);
            previous = cut.to.id;

            auto node = start.node;
            if (i == 0) visited.insert(node);
            const auto& path = get(obj, "path", where);
            if (path.kind != Kind::Array || path.arr_val.empty())
                throw std::invalid_argument("Missing path for " + where);
            for (const auto& item : path.arr_val) {
                const auto name = text(item, where);
                if (!edges.contains(name)) throw std::invalid_argument("Unknown branch " + name + " in " + where);
                const auto& edge = edges.at(name);
                if (node != edge.a && node != edge.b)
                    throw std::invalid_argument("Disconnected branch " + name + " in " + where);
                node = node == edge.a ? edge.b : edge.a;
                if (!visited.insert(node).second) throw std::invalid_argument("Repeated node in " + where);
                cut.run = add(cut.run, edge.length);
                cut.path.push_back(name);
            }
            if (node != stop.node) throw std::invalid_argument("Path ends at the wrong node for " + where);
            cut.length = add(cut.run, cut.loop);
            for (const auto* end : {&cut.from, &cut.to})
                cut.length = add(cut.length, add(end->strip, end->crimp));
            stock[cut.type] = add(stock[cut.type], cut.length);
            cuts.push_back(std::move(cut));
        }
    }

    Bundle(const Value& report, const Value& data) {
        const auto& cable = object(report, "cable report");
        const auto& findings = get(cable, "findings", "cable report");
        if (dimension(cable, "schema_version", "cable report") != 1 ||
            field(cable, "status", "cable report") != "pass" ||
            findings.kind != Kind::Array || !findings.arr_val.empty())
            throw std::invalid_argument("Use a passing version 1 cable check report");
        const auto& pins = object(get(cable, "terminals", "cable report"), "terminals");
        const auto& checked = object(get(cable, "wires", "cable report"), "checked wires");
        const auto& spec = object(data, "bundle", {"units", "branches", "ends", "wires"});
        units = field(spec, "units", "bundle");
        if (units != "mm" && units != "um") throw std::invalid_argument("Use mm or um for the bundle");
        for (const auto& [name, value] : object(get(spec, "branches", "bundle"), "branches")) {
            check_text(name, "branches");
            const auto& obj = object(value, name, {"from", "to", "length"});
            Edge edge{field(obj, "from", name), field(obj, "to", name), dimension(obj, "length", name)};
            if (edge.a == edge.b || !edge.length) throw std::invalid_argument("Invalid branch " + name);
            edges.emplace(name, std::move(edge));
        }
        read_ends(object(get(spec, "ends", "bundle"), "ends"), pins);
        const auto& wires = object(get(spec, "wires", "bundle"), "wires");
        if (checked.empty() || checked.size() != wires.size())
            throw std::invalid_argument("Map each checked wire exactly once");
        for (const auto& [id, pair] : checked) {
            check_text(id, "wires");
            wire(id, get(wires, id, "bundle wires"), pair, pins);
        }
        for (const auto& [id, end] : ends) {
            // Two cuts meet at an inline splice. A module splice can have more legs.
            const bool valid_splice = pins.contains(id) ? end.uses >= 2 : end.uses == 2;
            if (!end.uses || (end.splice && !valid_splice))
                throw std::invalid_argument("Unused end or inconsistent splice " + id);
        }
    }

    HarnessCutList render() const;
};

HarnessCutList Bundle::render() const {
    std::ostringstream json, csv;
    json.imbue(std::locale::classic());
    csv.imbue(std::locale::classic());
    json << R"({"units":)" << std::quoted(units) << R"(,"cuts":[)";
    csv << "kind,units,item,quantity,wire,segment,from,from_part,from_strip,from_crimp,from_source,"
           "to,to_part,to_strip,to_crimp,to_source,run,loop,loop_source,path\n";
    for (const auto& cut : cuts) {
        if (&cut != &cuts.front()) json << ',';
        json << R"({"wire":)" << std::quoted(cut.wire) << R"(,"segment":)" << cut.index
             << R"(,"type":)" << std::quoted(cut.type) << R"(,"length":)" << cut.length;
        csv << "cut," << units << ',' << std::quoted(cut.type, '"', '"') << ',' << cut.length
            << ',' << std::quoted(cut.wire, '"', '"') << ',' << cut.index;
        const auto write_end = [&](const char* key, const Finish& finish) {
            const auto& end = ends.at(finish.id);
            json << ",\"" << key << R"(":{"id":)" << std::quoted(finish.id)
                 << (end.splice ? R"(,"splice":)" : R"(,"part":)") << std::quoted(end.part)
                 << R"(,"strip":)" << finish.strip << R"(,"crimp":)" << finish.crimp
                 << R"(,"source":)" << std::quoted(finish.source) << '}';
            csv << ',' << std::quoted(finish.id, '"', '"') << ',' << std::quoted(end.part, '"', '"')
                << ',' << finish.strip << ',' << finish.crimp << ',' << std::quoted(finish.source, '"', '"');
        };
        write_end("from", cut.from);
        write_end("to", cut.to);
        std::ostringstream path;
        path << '[';
        for (const auto& name : cut.path) {
            if (&name != &cut.path.front()) path << ',';
            path << std::quoted(name);
        }
        path << ']';
        json << R"(,"run":)" << cut.run << R"(,"loop":)" << cut.loop
             << R"(,"loop_source":)" << std::quoted(cut.loop_source) << R"(,"path":)" << path.str() << '}';
        csv << ',' << cut.run << ',' << cut.loop << ',' << std::quoted(cut.loop_source, '"', '"')
            << ',' << std::quoted(path.str(), '"', '"') << '\n';
    }
    json << ']';
    const auto totals = [&](const char* kind, const auto& items, const std::string& unit) {
        json << ",\"" << kind << "\":{";
        bool first = true;
        for (const auto& [name, quantity] : items) {
            if (!first) json << ',';
            first = false;
            json << std::quoted(name) << ':' << quantity;
            csv << kind << ',' << unit << ',' << std::quoted(name, '"', '"') << ',' << quantity
                << std::string(16, ',') << '\n';
        }
        json << '}';
    };
    totals("stock", stock, units);
    totals("terminals", terminals, "each");
    totals("splices", splices, "each");
    json << "}\n";
    return {json.str(), csv.str()};
}

}  // namespace

HarnessCutList harness_cut_list(std::string_view cable_report, std::string_view bundle) {
    return Bundle(parse(cable_report, "cable report"), parse(bundle, "bundle")).render();
}

}  // namespace kr
