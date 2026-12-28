// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_lint.hpp"

#include "kr/geometry.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Node = KiCadSExpr;
using Json = detail::JsonValue;
using Nets = std::map<std::string, std::set<std::string>>;
using Pin = schematic::Pin;
constexpr double grid = 1.27;

std::string quote(std::string_view value) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << '"';
    for (unsigned char c : value) {
        if (c < 32) s << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c);
        else {
            if (c == '"' || c == '\\') s << '\\';
            s << c;
        }
    }
    return s.str() + '"';
}

Vec2 point(schematic::Point p) { return {p.x, p.y}; }

Vec2 xy(const Node& n, std::string_view field) {
    const auto* a = n.find(field);
    if (!a) throw std::invalid_argument("Missing " + std::string(field));
    return {a->number_at(1), a->number_at(2)};
}

Vec2 middle(Box b) { return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }

bool overlaps(Box a, Box b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

Box frame(const Node& root) {
    static const std::map<std::string, Vec2> papers{
        {"A5", {210,148}}, {"A4", {297,210}}, {"A3", {420,297}}, {"A2", {594,420}},
        {"A1", {841,594}}, {"A0", {1189,841}}, {"A", {279.4,215.9}}, {"B", {431.8,279.4}},
        {"C", {558.8,431.8}}, {"D", {863.6,558.8}}, {"E", {1117.6,863.6}},
        {"USLetter", {279.4,215.9}}, {"USLegal", {355.6,215.9}}, {"USLedger", {431.8,279.4}}};
    const auto* paper = root.find("paper");
    const auto name = paper ? paper->atom_at(1) : "A4";
    Vec2 size;
    if (name == "User") size = {paper->number_at(2), paper->number_at(3)};
    else {
        if (!papers.contains(name)) throw std::invalid_argument("Unknown paper " + name);
        size = papers.at(name);
        if (paper && paper->size() > 2 && paper->atom_at(2) == "portrait") std::swap(size.x, size.y);
    }
    return {10, 10, size.x - 10, size.y - 10};
}

struct Wire {
    Vec2 a, b;
    std::string id;
};

// Clip the segment to the box. Return the first point in the box.
std::optional<Vec2> crossing(const Wire& wire, Box box) {
    double lo = 0, hi = 1;
    auto clip = [&](double a, double b, double left, double right) {
        if (a == b) return left <= a && a <= right;
        double u = (left - a) / (b - a), v = (right - a) / (b - a);
        lo = std::max(lo, std::min(u, v));
        hi = std::min(hi, std::max(u, v));
        return lo <= hi;
    };
    if (clip(wire.a.x, wire.b.x, box.x0, box.x1) && clip(wire.a.y, wire.b.y, box.y0, box.y1))
        return wire.a + (wire.b - wire.a) * lo;
    return {};
}

// Round rotations to nanometres before comparison.
using Key = std::pair<long long, long long>;
Key key(Vec2 p) {
    if (!(std::abs(p.x) < 1e7 && std::abs(p.y) < 1e7)) throw std::invalid_argument("Invalid coordinate");
    return {std::llround(p.x * 1e6), std::llround(p.y * 1e6)};
}

struct Connections {
    std::map<Key, Key> parent;
    std::map<std::string, Key> names;
    std::set<Key> terminals;

    Key root(Key k) {
        parent.try_emplace(k, k);
        while (parent.at(k) != k) {
            parent.at(k) = parent.at(parent.at(k));
            k = parent.at(k);
        }
        return k;
    }

    void join(Key a, Key b) {
        const auto first = root(a), second = root(b);
        parent.at(second) = first;
    }

    void label(const std::string& name, Key k) {
        terminals.insert(k);
        join(names.try_emplace(name, k).first->second, k);
    }
};

struct Check {
    SchematicLintReport report;
    Box page;
    std::map<std::string, Box> bodies, texts;
    std::map<std::string, std::string> rails;
    std::set<std::string> flags;
    std::vector<Wire> wires;
    Connections graph;

    void add(std::string code, Vec2 at, const std::string& id, const std::string& other = {}) {
        const auto [x, y] = key(at);
        report.findings.push_back({std::move(code), id, other, x / 1e6, y / 1e6});
    }

    void on_grid(Vec2 p, const std::string& code, const std::string& id, const std::string& pin = {}) {
        const auto [x, y] = key(p);
        if (x % 1270000 || y % 1270000) add(code, p, id, pin);
    }

    void extent(const std::string& id, Box b) {
        if (b.x0 < page.x0 || b.y0 < page.y0 || b.x1 > page.x1 || b.y1 > page.y1)
            add("frame_overflow", middle(b), id);
        if (overlaps(b, {page.x1 - 108, page.y1 - 32, page.x1, page.y1}))
            add("title_block_overlap", middle(b), id);
    }

    void objects(Node& sheet) {
        page = frame(sheet);
        for (const auto& n : sheet.items) {
            if (!n.is_list) continue;
            const auto& kind = n.head();
            if (kind == "symbol") {
                const auto id = n.find("uuid") ? n.find("uuid")->atom_at(1) : drawing_object_id(n);
                const auto lib = n.find("lib_id") ? n.find("lib_id")->atom_at(1) : "";
                if (lib == "power:PWR_FLAG") flags.insert(id);
                else if (lib.starts_with("power:")) {
                    rails[id] = lib.substr(6);
                    for (auto* p : n.find_all("property"))
                        if (p->atom_at(1) == "Value" && !p->atom_at(2).empty()) rails[id] = p->atom_at(2);
                }
            } else if (kind == "label" || kind == "global_label" || kind == "hierarchical_label") {
                graph.label(n.atom_at(1), key(xy(n, "at")));
            } else if (kind == "junction") {
                graph.root(key(xy(n, "at")));
            } else if (kind == "text_box") {
                auto& b = texts[drawing_object_id(n)];
                const auto p = xy(n, "at");
                b.add(p);
                b.add(p + xy(n, "size"));
                extent(drawing_object_id(n), b);
            }
        }
        // A text box has explicit bounds. The viewer only resolves free text.
        std::erase_if(sheet.items, [](const Node& n) { return n.is_list && n.head() == "text_box"; });
    }

    void drawings(const schematic::Sheet& sheet) {
        std::vector<DrawingBounds> bounds;
        const auto audit = audit_sheet(sheet, bounds);
        for (const auto& item : bounds) {
            Box b{item.left, item.top, item.right, item.bottom};
            if (item.text) texts[item.id] = b;
            else if (item.id.find("/pin/") == std::string::npos)
                bodies[item.id.substr(0, item.id.find('/'))].add(b);
            if (item.text || item.id.find("/pin/") != std::string::npos) extent(item.id, b);
        }
        for (const auto& f : audit.collisions) {
            const auto& id = texts.contains(f.first) ? f.first : f.second;
            add("text_collision", middle(texts.at(id)), f.first, f.second);
        }
        for (const auto& message : audit.unavailable) add("unavailable", {}, message);
        for (auto i = bodies.begin(); i != bodies.end(); ++i) {
            const auto& [id, b] = *i;
            extent(id, b);
            for (auto j = bodies.begin(); j != i; ++j)
                if (overlaps(b, j->second)) add("symbol_overlap", middle(b), id, j->first);
        }
        for (const auto& s : sheet.strokes) {
            if (s.ink == schematic::Ink::Symbol) continue;
            Box b;
            for (auto p : s.points) b.add(point(p));
            if (s.ink != schematic::Ink::Wire) {
                extent(s.id, b.inflated(s.radius + s.width / 2));
                continue;
            }
            for (std::size_t i = 1; i < s.points.size(); ++i) {
                const Wire wire{point(s.points[i - 1]), point(s.points[i]), s.id.substr(5)};
                wires.push_back(wire);
                graph.join(key(wire.a), key(wire.b));
                if (key(wire.a) == key(wire.b)) add("zero_length_wire", wire.a, wire.id);
                for (auto p : {wire.a, wire.b}) {
                    on_grid(p, "off_grid_wire", wire.id);
                    if (!page.contains(p)) add("frame_overflow", p, wire.id);
                }
                if (auto p = crossing(wire, {page.x1 - 108, page.y1 - 32, page.x1, page.y1}))
                    add("title_block_overlap", *p, wire.id);
                for (const auto& [id, box] : texts)
                    if (auto p = crossing(wire, box)) add("wire_crosses_text", *p, wire.id, id);
            }
        }
    }

    void contacts(const schematic::Sheet& sheet) {
        std::map<Key, std::set<std::string>> owners;
        for (const auto& pin : sheet.pins) {
            const auto p = point(pin.contact);
            const auto k = key(p);
            graph.terminals.insert(k);
            graph.root(k);
            owners[k].insert(pin.symbol_id);
            on_grid(p, "off_grid_pin", pin.symbol_id, pin.number);
            extent(pin.symbol_id, {p.x, p.y, p.x, p.y});
            if (!rails.contains(pin.symbol_id)) continue;
            const auto& name = rails.at(pin.symbol_id);
            graph.label(name, k);
            if (bodies.contains(pin.symbol_id)) {
                const double dy = middle(bodies.at(pin.symbol_id)).y - p.y;
                const bool ground = name.find("GND") != std::string::npos || name == "VSS";
                if ((ground && dy < -1e-6) || (!ground && !name.starts_with("-") && dy > 1e-6))
                    add("inverted_power", p, pin.symbol_id, name);
            }
        }

        // Only an explicit contact can join the interiors of two wires.
        std::map<Key, int> degree;
        for (const auto& w : wires) {
            const auto a = key(w.a), b = key(w.b);
            for (const auto& [k, parent] : graph.parent) {
                const Vec2 p{k.first / 1e6, k.second / 1e6};
                if (dist_point_segment(p, w.a, w.b) > 0.0000005) continue;
                graph.join(k, a);
                degree[k] += k == a || k == b ? 1 : 2;
            }
            for (const auto& [id, box] : bodies) {
                if (owners[a].contains(id) || owners[b].contains(id)) continue;
                if (auto p = crossing(w, box)) add("wire_crosses_symbol", *p, w.id, id);
            }
        }
        for (const auto& w : wires)
            for (auto p : {w.a, w.b})
                if (!graph.terminals.contains(key(p)) && degree[key(p)] < 2) add("free_end", p, w.id);
    }

    void nets(const schematic::Sheet& sheet, const Nets* expected) {
        std::map<Key, std::vector<const Pin*>> groups;
        std::map<Key, std::set<std::string>> names;
        for (const auto& pin : sheet.pins) groups[graph.root(key(point(pin.contact)))].push_back(&pin);
        for (const auto& [name, k] : graph.names) names[graph.root(k)].insert(name);
        std::set<std::string> seen;
        for (const auto& [group, pins] : groups) {
            const Pin *source = nullptr, *sink = nullptr, *driver = nullptr;
            std::vector<const Pin*> markers;
            std::set<std::string> nodes;
            for (const auto* pin : pins) {
                if (flags.contains(pin->symbol_id)) {
                    markers.push_back(pin);
                    continue;
                }
                if (pin->electrical_type == "power_in") sink = pin;
                if (pin->electrical_type == "power_out") source = pin;
                if (pin->electrical_type == "power_out" || pin->electrical_type == "output") {
                    if (driver) add("pin_conflict", point(pin->contact), pin->symbol_id, driver->symbol_id);
                    driver = pin;
                }
                if (!rails.contains(pin->symbol_id)) nodes.insert(pin->reference + "." + pin->number);
            }
            if (sink && !source && markers.empty())
                add("missing_pwr_flag", point(sink->contact), sink->symbol_id, sink->number);
            for (std::size_t i = 0; i < markers.size(); ++i) {
                const auto* m = markers[i];
                if (i || source || !sink)
                    add("redundant_pwr_flag", point(m->contact), m->symbol_id,
                        source ? source->symbol_id : i ? markers.front()->symbol_id : "");
            }
            if (!expected || nodes.empty()) continue;
            const auto& labels = names[group];
            const auto name = labels.empty() ? "" : *labels.begin();
            seen.insert(name);
            if (labels.size() != 1 || !expected->contains(name) || expected->at(name) != nodes)
                add("net_mismatch", point(pins.front()->contact), pins.front()->symbol_id, name);
        }
        if (expected)
            for (const auto& [name, nodes] : *expected)
                if (!seen.contains(name)) add("net_mismatch", {}, name);
    }

    SchematicLintReport run(std::string_view raw, const std::string& project, const Nets* expected) {
        auto root = parse_kicad_sexpr(raw);
        if (root.head() != "kicad_sch") throw std::invalid_argument("Expected kicad_sch");
        objects(root);
        const auto sheet = schematic::resolve_sheet(root, project);
        drawings(sheet);
        contacts(sheet);
        nets(sheet, expected);
        return std::move(report);
    }
};

void keys(const Json& v, std::initializer_list<std::string_view> allowed) {
    if (v.kind != Json::Kind::Object) throw std::invalid_argument("Expected a plan object");
    for (const auto& [k, value] : v.obj_val)
        if (std::find(allowed.begin(), allowed.end(), k) == allowed.end())
            throw std::invalid_argument("Unknown plan key " + k);
}

const Json& field(const Json& v, const std::string& name, Json::Kind kind) {
    const auto it = v.obj_val.find(name);
    if (it == v.obj_val.end() || it->second.kind != kind) throw std::invalid_argument("Invalid " + name);
    return it->second;
}

std::string string(const Json& v, const std::string& name) {
    auto s = field(v, name, Json::Kind::String).str_val;
    if (s.empty() || s.find_first_of("\r\n\t\0", 0, 4) != std::string::npos)
        throw std::invalid_argument("Invalid " + name);
    return s;
}

Vec2 location(const Json& v, const std::string& name, Vec2 origin = {}) {
    const auto& a = field(v, name, Json::Kind::Array).arr_val;
    if (a.size() != 2 || !a[0].is_int || !a[1].is_int ||
        std::abs(a[0].num_val) > 100000 || std::abs(a[1].num_val) > 100000)
        throw std::invalid_argument("Expected two grid indices for " + name);
    return origin + Vec2{a[0].num_val, a[1].num_val} * grid;
}

SchematicProjectSpec resolve(const Json& plan, Nets& expected) {
    keys(plan, {"project", "paper", "lib_symbols", "blocks", "expected_nets"});
    SchematicProjectSpec spec;
    auto& sheet = spec.root_sheet;
    if (plan.obj_val.contains("project")) spec.project_name = string(plan, "project");
    if (plan.obj_val.contains("paper")) sheet.paper = string(plan, "paper");
    std::set<std::string> refs, blocks, nodes, libraries;
    if (plan.obj_val.contains("lib_symbols")) {
        for (const auto& entry : field(plan, "lib_symbols", Json::Kind::Array).arr_val) {
            auto lib = detail::schematic_library_entry(entry);
            if (!libraries.insert(lib.lib_id).second) throw std::invalid_argument("Duplicate symbol " + lib.lib_id);
            sheet.lib_symbols.push_back(std::move(lib));
        }
    }
    for (const auto& b : field(plan, "blocks", Json::Kind::Array).arr_val) {
        keys(b, {"name", "origin", "symbols", "wires", "labels", "junctions"});
        const auto name = string(b, "name");
        if (!blocks.insert(name).second) throw std::invalid_argument("Duplicate block " + name);
        const auto origin = location(b, "origin");
        for (auto kind : {"symbols", "wires", "labels", "junctions"}) {
            if (!b.obj_val.contains(kind)) continue;
            for (const auto& item : field(b, kind, Json::Kind::Array).arr_val) {
                if (std::string_view(kind) == "wires") {
                    keys(item, {"from", "to"});
                    const auto a = location(item, "from", origin), z = location(item, "to", origin);
                    auto& wire = sheet.wires.emplace_back();
                    wire.x1_mm = a.x;
                    wire.y1_mm = a.y;
                    wire.x2_mm = z.x;
                    wire.y2_mm = z.y;
                } else if (std::string_view(kind) == "symbols") {
                    keys(item, {"ref", "lib_id", "value", "at", "angle", "mirror"});
                    auto& s = sheet.symbols.emplace_back();
                    s.reference = string(item, "ref");
                    if (!refs.insert(s.reference).second) throw std::invalid_argument("Duplicate ref " + s.reference);
                    s.lib_id = string(item, "lib_id");
                    if (item.obj_val.contains("value")) s.value = string(item, "value");
                    const auto p = location(item, "at", origin);
                    s.x_mm = p.x;
                    s.y_mm = p.y;
                    if (item.obj_val.contains("angle")) {
                        s.angle_deg = field(item, "angle", Json::Kind::Number).num_val;
                        if (s.angle_deg < 0 || s.angle_deg >= 360 || std::fmod(s.angle_deg, 90) != 0)
                            throw std::invalid_argument("Invalid angle");
                    }
                    if (item.obj_val.contains("mirror")) {
                        s.mirror = string(item, "mirror");
                        if (s.mirror != "x" && s.mirror != "y") throw std::invalid_argument("Invalid mirror");
                    }
                } else if (std::string_view(kind) == "labels") {
                    keys(item, {"text", "at"});
                    auto& label = sheet.labels.emplace_back();
                    label.text = string(item, "text");
                    const auto p = location(item, "at", origin);
                    label.x_mm = p.x;
                    label.y_mm = p.y;
                } else {
                    keys(item, {"at"});
                    const auto p = location(item, "at", origin);
                    auto& junction = sheet.junctions.emplace_back();
                    junction.x_mm = p.x;
                    junction.y_mm = p.y;
                }
            }
        }
    }
    // KiCad compares these hidden fields with the installed Device library during ERC.
    if (!libraries.contains("Device:R") &&
        std::any_of(sheet.symbols.begin(), sheet.symbols.end(), [](const auto& s) { return s.lib_id == "Device:R"; })) {
        auto resistor = builtin_schematic_lib_symbol("Device:R").value();
        resistor.library_metadata = {{"ki_keywords", "R res resistor"}, {"ki_fp_filters", "R_*"}};
        sheet.lib_symbols.push_back(std::move(resistor));
    }
    if (refs.empty()) throw std::invalid_argument("The plan has no symbols");
    for (const auto& [name, pins] : field(plan, "expected_nets", Json::Kind::Object).obj_val) {
        if (name.empty() || pins.kind != Json::Kind::Array || pins.arr_val.empty())
            throw std::invalid_argument("Invalid net " + name);
        for (const auto& p : pins.arr_val) {
            if (p.kind != Json::Kind::String || p.str_val.empty() || !nodes.insert(p.str_val).second)
                throw std::invalid_argument("Invalid or duplicate pin on " + name);
            expected[name].insert(p.str_val);
        }
    }
    return spec;
}

}  // namespace

std::string SchematicLintReport::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15) << "{\"pass\":" << (passed() ? "true" : "false") << ",\"findings\":[";
    bool first = true;
    for (const auto& f : findings) {
        if (!first) out << ',';
        first = false;
        out << "{\"code\":" << quote(f.code) << ",\"object\":" << quote(f.object)
            << ",\"related\":" << quote(f.related) << ",\"x_mm\":" << f.x_mm << ",\"y_mm\":" << f.y_mm << '}';
    }
    return out.str() + "]}";
}

SchematicLintReport lint_schematic(std::string_view sheet) {
    return Check{}.run(sheet, {}, nullptr);
}

SchematicLintReport preflight_schematic_plan(std::string_view plan, const std::filesystem::path& output) {
    Json json;
    std::string error;
    if (!detail::StrictJsonParser(plan).parse(json, error)) throw std::invalid_argument(error);
    Nets expected;
    auto spec = resolve(json, expected);
    if (!output.empty()) {
        if (output.extension() != ".kicad_sch") throw std::invalid_argument("Expected a .kicad_sch target");
        spec.root_sheet.file_name = output.filename().string();
    }
    const auto files = generate_schematic_project(spec);
    auto result = Check{}.run(files.at(0).content, spec.project_name, &expected);
    if (result.passed() && !output.empty())
        write_schematic_project_files(output.has_parent_path() ? output.parent_path().string() : ".", files);
    return result;
}

}  // namespace kr
