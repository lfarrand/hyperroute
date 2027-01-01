// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/circuit_json_io.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace kr {
namespace {
using Json = detail::JsonValue;
using Node = KiCadSExpr;
using Key = std::pair<std::string, std::string>;
using Point = std::pair<double, double>;
using Ring = std::vector<Point>;
using Strings = std::vector<std::string>;

// KiCad and JSON share the escapes for quotes, backslashes and whitespace.
std::string quote(std::string_view text) {
    for (unsigned char c : text)
        if (c < 32 && c != '\n' && c != '\t' && c != '\r')
            throw std::invalid_argument("Unsupported control character");
    return quote_kicad_string(text);
}

std::string number(double value) {
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::fixed, 6);
    if (ec != std::errc{} || !std::isfinite(value)) throw std::invalid_argument("Invalid dimension");
    while (end[-1] == '0')
        --end;
    if (end[-1] == '.') --end;
    std::string result(buf, end);
    return result == "-0" ? "0" : result;
}

std::string array(const Strings& items) {
    std::string out = "[";
    for (const auto& item : items) {
        if (out.size() > 1) out += ",";
        out += item;
    }
    return out + "]";
}

struct Report {
    Strings losses;
    size_t skipped = 0;
    void add(const Key& key, const std::string& reason, const std::string& action = "skipped") {
        if (action == "skipped") ++skipped;
        losses.push_back("{\"element_type\":" + quote(key.first) + ",\"element_id\":" + quote(key.second) +
                         ",\"reason\":" + quote(reason) + ",\"approximation_applied\":" + quote(action) + "}");
    }
    std::string json() const {
        return std::string("{\"lossless\":") + (losses.empty() ? "true" : "false") +
               ",\"skipped\":" + std::to_string(skipped) +
               ",\"approximated\":" + std::to_string(losses.size() - skipped) + ",\"losses\":" + array(losses) +
               "}\n";
    }
};

Point rotate(Point p, double degrees) {
    double a = degrees * (std::numbers::pi / 180);
    return {p.first * std::cos(a) - p.second * std::sin(a), p.first * std::sin(a) + p.second * std::cos(a)};
}

Ring rectangle(Point a, Point b) { return {a, {b.first, a.second}, b, {a.first, b.second}}; }

bool listed(const std::string& names, const std::string& key) {
    return key.find(' ') == std::string::npos && (" " + names + " ").find(" " + key + " ") != std::string::npos;
}

const Json& field(const Json& j, const std::string& key) {
    static const Json empty;
    auto it = j.obj_val.find(key);
    return it == j.obj_val.end() ? empty : it->second;
}

std::string text(const Json& j, const std::string& key, const std::string& fallback = {}) {
    const auto& val = field(j, key);
    if (val.is_int) return std::to_string(val.int_val);
    return val.str_val.empty() ? fallback : val.str_val;
}

double num(const Json& j, const std::string& key) {
    const auto& val = field(j, key);
    if (val.kind != Json::Kind::Number) throw std::invalid_argument("Missing or invalid " + key);
    return val.num_val;
}

double num(const Json& j, const std::string& key, double fallback) {
    return j.obj_val.contains(key) ? num(j, key) : fallback;
}

Point point(const Json& j) { return {num(j, "x"), num(j, "y")}; }
std::string xy(Point p) { return number(p.first) + " " + number(-p.second); }

struct Element {
    Key key;
    const Json& row;
};

// Join namespaced IDs first. A trace can precede its ports and net.
struct Connectivity {
    std::map<Key, Key> parents;
    std::map<Key, std::string> names;
    Key root(Key k) {
        while (parents.contains(k)) {
            auto& next = parents.at(k);
            if (parents.contains(next)) next = parents.at(next);
            k = next;
        }
        return k;
    }
    void join(const Key& key, const std::string& type, const std::string& id) {
        if (id.empty()) return;
        auto a = root(key), b = root({type, id});
        if (a != b) parents[b] = a;
    }
    void link(const Element& e) {
        for (std::string type : {"source_net", "source_trace", "source_port", "pcb_port", "pcb_trace", "net"})
            join(e.key, type, text(e.row, type + "_id"));
        if (e.key.first == "source_trace")
            for (std::string type : {"source_port", "source_net"})
                for (const auto& id : field(e.row, "connected_" + type + "_ids").arr_val)
                    join(e.key, type, id.str_val);
        if (e.key.first == "pcb_trace")
            for (const auto& p : field(e.row, "route").arr_val)
                for (auto key : {"start_pcb_port_id", "end_pcb_port_id"})
                    join(e.key, "pcb_port", text(p, key));
    }
};

const std::map<std::string, std::string> fields{
    {"pcb_board", "outline center width height thickness num_layers"},
    {"source_component", "name footprint value"},
    {"pcb_component", "name footprint source_component_id center rotation layer"},
    {"source_net", "name"},
    {"source_trace", "connected_source_port_ids connected_source_net_ids"},
    {"source_port", "source_component_id pin_number name"},
    {"pcb_port", "source_port_id pcb_component_id x y layers"},
    {"pcb_smtpad", "pcb_component_id pcb_port_id source_port_id port_hints pad_number x y shape width height "
                   "radius layer ccw_rotation rotation"},
    {"pcb_plated_hole", "pcb_component_id pcb_port_id source_port_id port_hints pad_number x y shape "
                        "outer_diameter hole_diameter layers"},
    {"pcb_trace", "route"},
    {"pcb_via", "x y outer_diameter hole_diameter layers from_layer to_layer pcb_trace_id"},
    {"pcb_copper_pour", "layer shape points polygon center width height clearance"},
    {"pcb_silkscreen_text", "text anchor_position anchor_alignment font_size layer ccw_rotation x y"}};

struct Import {
    Report report;
    Connectivity graph;
    std::map<std::string, std::vector<Element>> groups;
    std::map<Key, const Json*> index;
    std::set<Key> used;
    std::map<std::string, std::string> layers{{"top", "F.Cu"}, {"bottom", "B.Cu"}};
    std::map<Key, std::string> vias;
    std::string board;

    void audit(const Key& key, const Json& obj, const std::string& known) {
        for (const auto& [name, value] : obj.obj_val)
            if (!listed(known, name)) report.add(key, "Unsupported field " + name);
    }

    void collect(const Json& rows) {
        size_t i = 0;
        for (const auto& row : rows.arr_val) {
            auto kind = text(row, "type", "unknown");
            Key key{kind, text(row, kind + "_id", text(row, "id", kind + "_" + std::to_string(i++)))};
            if (!fields.contains(kind)) {
                report.add(key, "Unsupported Circuit JSON element");
                continue;
            }
            if (!index.emplace(key, &row).second) throw std::invalid_argument("Duplicate ID " + key.second);
            audit(key, row,
                  fields.at(kind) + " type id " + kind + "_id source_net_id source_trace_id net net_name net_id");
            for (auto name : {"center", "anchor_position"})
                audit(key, field(row, name), "x y");
            for (auto name : {"outline", "points", "polygon"})
                for (const auto& p : field(row, name).arr_val)
                    audit(key, p, "x y");
            groups[kind].push_back({key, row});
            graph.link(groups[kind].back());
        }
        for (const auto& [key, row] : index) {
            auto name = key.first == "source_net" ? text(*row, "name", key.second)
                                                  : text(*row, "net_name", text(*row, "net"));
            if (name.empty()) continue;
            auto [it, inserted] = graph.names.emplace(graph.root(key), name);
            if (!inserted && it->second != name) report.add(key, "Conflicting net names", "used " + it->second);
        }
        for (const auto& [key, row] : index)
            if (auto id = text(*row, "source_net_id"); !id.empty()) graph.names.emplace(graph.root(key), id);
        for (auto kind : {"source_trace", "pcb_trace"})
            for (const auto& e : groups[kind])
                graph.names.emplace(graph.root(e.key), e.key.second);
    }

    std::string net(const Element& e) {
        auto it = graph.names.find(graph.root(e.key));
        if (it != graph.names.end()) return "(net " + quote(it->second) + ")";
        if (e.key.first == "pcb_via" || e.key.first == "pcb_copper_pour")
            report.add(e.key, "No net association", "unconnected copper");
        return {};
    }

    std::string layer(const Element& e, const Json& j) {
        auto name = text(j, "layer", "top");
        if (layers.contains(name)) return layers.at(name);
        report.add(e.key, "Unknown layer " + name, "used top");
        return "F.Cu";
    }

    std::string polygon(const Element& e) {
        Ring ring;
        const auto& j = e.row;
        for (auto name : {"outline", "points", "polygon"}) {
            if (!j.obj_val.contains(name)) continue;
            if (std::string_view(name) == "outline" && field(j, name).arr_val.empty() &&
                field(j, name).kind == Json::Kind::Array && j.obj_val.contains("width"))
                continue;
            for (const auto& p : field(j, name).arr_val)
                ring.push_back(point(p));
            if (ring.size() < 3) throw std::invalid_argument("Incomplete polygon");
            break;
        }
        if (ring.empty()) {
            if (text(j, "shape", "rect") != "rect") throw std::invalid_argument("Unsupported pour shape");
            auto [x, y] = point(field(j, "center"));
            double w = num(j, "width") / 2, h = num(j, "height") / 2;
            ring = rectangle({x - w, y - h}, {x + w, y + h});
        } else if (e.key.first == "pcb_copper_pour" && text(j, "shape", "polygon") != "polygon")
            report.add(e.key, "Non-polygon pour with points", "used polygon points");
        std::string pts = "(pts";
        for (auto p : ring)
            pts += " (xy " + xy(p) + ")";
        return pts + ")";
    }

    void outline(const Element& e) {
        double count = num(e.row, "num_layers", 2);
        if (count < 2 || count > 32 || std::fmod(count, 2) != 0) {
            report.add(e.key, "Unsupported layer count", "two copper layers");
            count = 2;
        }
        board = "(kicad_pcb (version 20260206) (generator \"circuit_json\")\n(general (thickness " +
                number(num(e.row, "thickness", 1.6)) + "))\n(layers (0 \"F.Cu\" signal)";
        for (int i = 1; i < count - 1; ++i) {
            auto n = std::to_string(i);
            auto name = "In" + n + ".Cu";
            layers["inner" + n] = name;
            board += " (" + std::to_string(2 * i + 2) + " " + quote(name) + " signal)";
        }
        board +=
            R"( (2 "B.Cu" signal) (5 "F.SilkS" user) (7 "B.SilkS" user) (1 "F.Mask" user) (3 "B.Mask" user) (13 "F.Paste" user) (15 "B.Paste" user) (25 "Edge.Cuts" user))
)";
        board +=
            "(gr_poly " + polygon(e) + " (stroke (width 0.05) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n";
        std::set<std::string> names;
        for (const auto& pair : graph.names)
            names.insert(pair.second);
        int id = 0;
        for (const auto& name : names)
            board += "(net " + std::to_string(++id) + " " + quote(name) + ")\n";
    }

    const Json& lookup(const Key& key) {
        static const Json empty;
        if (!index.contains(key)) return empty;
        used.insert(key);
        return *index.at(key);
    }

    void pad(const Element& e, Point center, double angle, int position) {
        const auto& j = e.row;
        auto [x, y] = point(j);
        auto local = rotate({x - center.first, y - center.second}, -angle);
        Key port_key{"pcb_port", text(j, "pcb_port_id")};
        const auto& port = lookup(port_key);
        if (num(port, "x", x) != x || num(port, "y", y) != y)
            report.add(port_key, "Port position differs from pad", "pad centre");
        Key source{"source_port", text(j, "source_port_id", text(port, "source_port_id"))};
        const auto& sp = lookup(source);
        const auto& hints = field(j, "port_hints").arr_val;
        auto pin = text(j, "pad_number",
                        text(sp, "pin_number", hints.empty() ? text(sp, "name") : hints.front().str_val));
        if (hints.size() > 1) report.add(e.key, "Multiple port hints", "single pad number");
        if (pin.empty()) {
            pin = std::to_string(position);
            report.add(e.key, "No pin number", "assigned " + pin);
        }
        if (text(sp, "name", pin) != pin) report.add(source, "Logical pin name", "pad number only");
        auto at = " (at " + xy(local) + " " + number(num(j, "ccw_rotation", num(j, "rotation", 0))) + ")";
        auto shape = text(j, "shape");
        std::string spec;
        if (e.key.first == "pcb_plated_hole") {
            if (!shape.empty() && shape != "circle") report.add(e.key, "Non-round hole", "circular hole");
            if (j.obj_val.contains("layers")) {
                std::set<std::string> span;
                for (const auto& side : field(j, "layers").arr_val)
                    span.insert(side.str_val);
                if (span.size() != layers.size() ||
                    !std::all_of(layers.begin(), layers.end(),
                                 [&](const auto& side) { return span.contains(side.first); }))
                    report.add(e.key, "Partial plated hole span", "all copper layers");
            }
            auto d = number(num(j, "outer_diameter"));
            spec = "thru_hole circle" + at + " (size " + d + " " + d + ") (drill " +
                   number(num(j, "hole_diameter")) + ") (layers \"*.Cu\" \"*.Mask\")";
        } else {
            auto copper = layer(e, j);
            auto side = copper.substr(0, 1);
            std::string mask = side == "I" ? "" : " " + quote(side + ".Paste") + " " + quote(side + ".Mask");
            double w, h;
            if (shape == "circle")
                w = h = 2 * num(j, "radius");
            else {
                w = num(j, "width");
                h = num(j, "height");
                if (!listed("rect rotated_rect oval", shape))
                    report.add(e.key, "Unsupported pad shape", "bounding rectangle");
                if (shape != "oval") shape = "rect";
            }
            spec = "smd " + shape + at + " (size " + number(w) + " " + number(h) + ") (layers " + quote(copper) +
                   mask + ")";
        }
        board += "(pad " + quote(pin) + " " + spec + " " + net(e) + ")\n";
    }

    void footprints() {
        std::map<std::string, std::vector<const Element*>> pads;
        for (auto kind : {"pcb_smtpad", "pcb_plated_hole"})
            for (const auto& e : groups[kind])
                pads[text(e.row, "pcb_component_id")].push_back(&e);
        int i = 0;
        for (const auto& e : groups["pcb_component"]) {
            const auto& j = e.row;
            auto center = point(field(j, "center"));
            auto angle = num(j, "rotation", 0);
            const auto& src = lookup({"source_component", text(j, "source_component_id")});
            auto ref = text(src, "name", text(j, "name", "U" + std::to_string(++i)));
            auto name = text(j, "footprint", text(src, "footprint", ref));
            board += "(footprint " + quote(name) + " (layer " + quote(layer(e, j)) + ") (at " + xy(center) + " " +
                     number(angle) + ")\n";
            for (auto key : {"Reference", "Value"}) {
                auto val = std::string_view(key) == "Reference" ? ref : text(src, "value", name);
                board +=
                    "(property " + quote(key) + " " + quote(val) + " (at 0 0) (layer \"F.SilkS\") (hide yes))\n";
            }
            int pos = 0;
            for (auto p : pads[e.key.second]) {
                try {
                    pad(*p, center, angle, ++pos);
                } catch (const std::invalid_argument& ex) {
                    report.add(p->key, ex.what());
                }
            }
            pads.erase(e.key.second);
            board += ")\n";
        }
        for (const auto& group : pads)
            for (auto p : group.second)
                report.add(p->key, "Missing PCB component");
        for (auto kind : {"source_component", "source_port", "pcb_port"})
            for (const auto& e : groups[kind])
                if (!used.contains(e.key)) report.add(e.key, "No matching footprint or pad");
        for (const auto& e : groups["source_trace"]) {
            const auto& ports = field(e.row, "connected_source_port_ids").arr_val;
            if (ports.empty()) report.add(e.key, "No source ports", "net only");
            for (const auto& id : ports)
                if (!index.contains({"source_port", id.str_val}))
                    report.add(e.key, "Missing source port " + id.str_val, "net only");
        }
    }

    void via(const Element& e, const Json& p) {
        auto from = text(p, "from_layer", "top"), to = text(p, "to_layer", "bottom");
        const auto& span = field(p, "layers").arr_val;
        if (!span.empty()) {
            from = span.front().str_val;
            to = span.back().str_val;
        }
        if (!((from == "top" && to == "bottom") || (from == "bottom" && to == "top")))
            report.add(e.key, "Unsupported layer span", "through via");
        if (!p.obj_val.contains("outer_diameter") || !p.obj_val.contains("hole_diameter"))
            report.add(e.key, "Missing via dimensions", "default diameter 0.8 mm or drill 0.4 mm");
        Key key{xy(point(p)), net(e)};
        auto spec = "(via (at " + key.first + ") (size " + number(num(p, "outer_diameter", 0.8)) + ") (drill " +
                    number(num(p, "hole_diameter", 0.4)) + ") (layers \"F.Cu\" \"B.Cu\") " + key.second + ")\n";
        auto [it, first] = vias.emplace(key, spec);
        if (first)
            board += spec;
        else if (it->second != spec || e.key.first == "pcb_via")
            report.add(e.key, "Coincident via", "kept first drill");
    }

    void trace(const Element& e) {
        const Json* last = nullptr;
        const auto& route = field(e.row, "route").arr_val;
        if (route.size() < 2) report.add(e.key, "Route has fewer than two points");
        for (const auto& p : route) {
            audit(e.key, p,
                  "route_type x y width layer start_pcb_port_id end_pcb_port_id from_layer to_layer "
                  "outer_diameter hole_diameter");
            auto kind = text(p, "route_type", "wire");
            if (kind != "wire" && kind != "via") {
                report.add(e.key, "Unsupported route element " + kind);
                last = nullptr;
                continue;
            }
            try {
                auto end = xy(point(p));
                if (last && xy(point(*last)) == end && kind == "wire" &&
                    text(*last, "route_type", "wire") == "wire")
                    report.add(e.key, "Zero-length wire");
                if (last && xy(point(*last)) != end) {
                    const auto& wire = kind == "wire" ? p : *last;
                    auto copper = layer(e, wire);
                    double w = num(wire, "width");
                    if (num(*last, "width", w) != w) report.add(e.key, "Variable width", "constant segment width");
                    if (text(*last, "layer", text(wire, "layer")) != text(wire, "layer"))
                        report.add(e.key, "Layer change without via", "destination layer");
                    board += "(segment (start " + xy(point(*last)) + ") (end " + end + ") (width " + number(w) +
                             ") (layer " + quote(copper) + ") " + net(e) + ")\n";
                }
                if (kind == "via") via(e, p);
                last = &p;
            } catch (const std::invalid_argument& ex) {
                report.add(e.key, ex.what());
                last = nullptr;
            }
        }
    }

    void graphic(const Element& e) {
        const auto& j = e.row;
        if (e.key.first == "pcb_copper_pour") {
            auto pts = polygon(e);
            board += "(zone " + net(e) + " (layer " + quote(layer(e, j)) +
                     ") (hatch edge 0.5) (connect_pads yes (clearance " + number(num(j, "clearance", 0.3)) +
                     ")) (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)) (polygon " +
                     pts + "))\n";
        } else {
            auto pos = point(j.obj_val.contains("anchor_position") ? field(j, "anchor_position") : j);
            if (text(j, "anchor_alignment", "center") != "center")
                report.add(e.key, "Text alignment", "centered at anchor");
            auto side = text(j, "layer");
            if (side != "top" && side != "bottom") report.add(e.key, "Unknown silkscreen layer", "used top");
            auto size = number(num(j, "font_size", 1));
            if (field(j, "text").kind != Json::Kind::String) throw std::invalid_argument("Missing text");
            board += "(gr_text " + quote(text(j, "text")) + " (at " + xy(pos) + " " +
                     number(num(j, "ccw_rotation", 0)) + ") (layer " +
                     quote(side == "bottom" ? "B.SilkS" : "F.SilkS") + ") (effects (font (size " + size + " " +
                     size + ") (thickness 0.15))" + (side == "bottom" ? " (justify mirror)" : "") + "))\n";
        }
    }

    CircuitJsonConversion run(const Json& rows) {
        collect(rows);
        if (groups["pcb_board"].size() != 1) throw std::invalid_argument("Expected one pcb_board");
        outline(groups["pcb_board"].front());
        footprints();
        // A standalone via supplies the drill for a coincident route transition.
        for (std::string kind : {"pcb_via", "pcb_trace", "pcb_copper_pour", "pcb_silkscreen_text"})
            for (const auto& e : groups[kind]) {
                try {
                    if (kind == "pcb_via")
                        via(e, e.row);
                    else if (kind == "pcb_trace")
                        trace(e);
                    else
                        graphic(e);
                } catch (const std::invalid_argument& ex) {
                    report.add(e.key, ex.what());
                }
            }
        return {board + ")\n", report.json()};
    }
};

std::string atom(const Node& n, std::string_view key) {
    auto p = n.find(key);
    return p && p->size() > 1 && !p->items[1].is_list ? p->atom_at(1) : "";
}
const Node& child(const Node& n, std::string_view key) {
    auto p = n.find(key);
    if (!p) throw std::runtime_error("Missing " + std::string(key));
    return *p;
}
double angle(const Node& at) { return at.size() > 3 ? at.number_at(3) : 0; }
Point position(const Node& n) { return {n.number_at(1), -n.number_at(2)}; }
std::string coords(Point p) { return "\"x\":" + number(p.first) + ",\"y\":" + number(p.second); }
std::string json_points(const Ring& ring) {
    Strings points;
    for (auto p : ring)
        points.push_back("{" + coords(p) + "}");
    return array(points);
}
Key identity(const Node& n) {
    auto id = atom(n, "uuid");
    if (id.empty()) id = atom(n, "tstamp");
    return {n.head(), id.empty() ? "offset:" + std::to_string(n.byte_start) : id};
}

struct Export {
    Report report;
    Strings rows;
    std::map<std::string, int> counts;
    std::map<std::string, std::string> layers{{"F.Cu", "top"}, {"B.Cu", "bottom"}};
    std::map<std::string, std::string> net_codes;
    struct Net {
        std::string id, trace;
        Strings ports;
    };
    std::map<std::string, Net> nets;

    std::string add(const std::string& type, const std::string& values) {
        auto id = type + "_" + std::to_string(++counts[type]);
        rows.push_back("{\"type\":" + quote(type) + "," + quote(type + "_id") + ":" + quote(id) + "," + values +
                       "}");
        return id;
    }

    // Each handler names the child lists it consumes. Check nested lists too.
    void audit(const Node& n, const std::string& simple, const std::string& handled = {}) {
        for (const auto& c : n.items) {
            if (!c.is_list || listed(handled, c.head())) continue;
            if (listed(simple + " uuid tstamp", c.head()))
                audit(c, "");
            else
                report.add(identity(c), "Unsupported " + n.head() + " field");
        }
    }

    std::string layer(const Node& n) {
        auto name = atom(n, "layer");
        if (!layers.contains(name)) throw std::runtime_error("Unknown copper layer " + name);
        return layers.at(name);
    }

    Net& register_net(const std::string& name) {
        auto& net = nets[name];
        if (net.id.empty()) net.id = add("source_net", "\"name\":" + quote(name));
        return net;
    }

    std::string connection(const Node& n, const std::string& port = {}) {
        auto name = atom(n, "net_name");
        if (auto p = n.find("net"); name.empty() && p && p->size() > 1) {
            name = p->atom_at(1);
            if (!p->items[1].quoted) {
                if (net_codes.contains(name))
                    name = net_codes.at(name);
                else {
                    if (name != "0") report.add(identity(n), "Unresolved net", "unconnected");
                    return {};
                }
            }
        }
        if (name.empty()) return {};
        auto& net = register_net(name);
        if (net.trace.empty()) net.trace = "source_trace_" + std::to_string(++counts["source_trace"]);
        if (!port.empty()) net.ports.push_back(quote(port));
        return ",\"source_net_id\":" + quote(net.id) + ",\"source_trace_id\":" + quote(net.trace);
    }

    Ring polygon(const Node& n) {
        const auto& pts = child(n, "pts");
        audit(pts, "xy");
        Ring ring;
        for (auto p : pts.find_all("xy"))
            ring.push_back(position(*p));
        if (ring.size() < 3 || pts.find("arc")) throw std::runtime_error("Incomplete or curved polygon");
        return ring;
    }

    void outline(const Node& root) {
        double thickness = 1.6;
        if (auto general = root.find("general")) {
            audit(*general, "thickness");
            if (auto t = general->find("thickness")) thickness = t->number_at(1);
        }
        if (auto table = root.find("layers")) {
            for (const auto& entry : table->items) {
                if (!entry.is_list) continue;
                if (entry.size() < 2 || entry.head().find_first_not_of("0123456789") != std::string::npos) {
                    report.add(identity(entry), "Unsupported layer entry");
                    continue;
                }
                auto name = entry.atom_at(1);
                if (name.starts_with("In") && name.ends_with(".Cu"))
                    layers[name] = "inner" + name.substr(2, name.size() - 5);
                if (entry.size() > 3) report.add(identity(entry), "Layer alias", "canonical name");
                audit(entry, "");
            }
        }
        Ring ring;
        std::vector<const Node*> lines;
        for (const auto& n : root.items) {
            if (atom(n, "layer") != "Edge.Cuts") continue;
            if (n.head() == "gr_line") {
                lines.push_back(&n);
                continue;
            }
            if ((n.head() != "gr_rect" && n.head() != "gr_poly") || !ring.empty()) {
                report.add(identity(n), "Unsupported or additional outline");
                continue;
            }
            audit(n, "start end layer fill width", "stroke pts");
            if (auto stroke = n.find("stroke")) audit(*stroke, "width type");
            try {
                if (n.head() == "gr_poly")
                    ring = polygon(n);
                else
                    ring = rectangle(position(child(n, "start")), position(child(n, "end")));
            } catch (const std::runtime_error& ex) {
                report.add(identity(n), ex.what());
            }
        }
        // KiCad does not require the line records to be ordered or oriented.
        if (ring.empty() && !lines.empty()) {
            std::multimap<Point, const Node*> adjacent;
            for (auto line : lines) {
                adjacent.emplace(position(child(*line, "start")), line);
                adjacent.emplace(position(child(*line, "end")), line);
            }
            ring.push_back(adjacent.begin()->first);
            std::set<const Node*> used;
            do {
                auto [first, end] = adjacent.equal_range(ring.back());
                auto it = std::find_if(first, end, [&](auto& p) { return !used.contains(p.second); });
                if (it == end) break;
                auto line = it->second;
                used.insert(line);
                audit(*line, "start end layer width", "stroke");
                if (auto stroke = line->find("stroke")) audit(*stroke, "width type");
                auto a = position(child(*line, "start")), b = position(child(*line, "end"));
                ring.push_back(ring.back() == a ? b : a);
            } while (ring.front() != ring.back());
            if (ring.size() < 4 || ring.back() != ring.front())
                ring.clear();
            else {
                ring.pop_back();
                std::erase_if(lines, [&](auto p) { return used.contains(p); });
            }
        }
        for (auto line : lines)
            report.add(identity(*line), "Open or additional outline");
        if (ring.empty()) {
            report.add(identity(root), "No closed outline");
            return;
        }
        auto [x, y] = ring.front();
        double right = x, top = y;
        for (auto [px, py] : ring) {
            x = std::min(x, px);
            y = std::min(y, py);
            right = std::max(right, px);
            top = std::max(top, py);
        }
        add("pcb_board", "\"outline\":" + json_points(ring) + ",\"width\":" + number(right - x) +
                             ",\"height\":" + number(top - y) + ",\"center\":{" +
                             coords({(x + right) / 2, (y + top) / 2}) + "},\"thickness\":" + number(thickness) +
                             ",\"num_layers\":" + std::to_string(layers.size()));
    }

    void pad(const Node& n, const Node& at, const std::string& component, const std::string& source) {
        auto mode = n.atom_at(2), shape = n.atom_at(3);
        if (mode != "smd" && mode != "thru_hole") throw std::runtime_error("Unsupported pad type " + mode);
        audit(n, "at size layers net", "drill");
        const auto& loc = child(n, "at");
        auto [dx, dy] = rotate(position(loc), angle(at));
        auto pos = coords({at.number_at(1) + dx, -at.number_at(2) + dy});
        const auto& size = child(n, "size");
        double w = size.number_at(1), h = size.number_at(2);
        Strings sides;
        std::string geometry;
        if (mode == "thru_hole") {
            const auto& drill = child(n, "drill");
            audit(drill, "");
            bool slot = drill.atom_at(1) == "oval";
            if (shape != "circle" || w != h || slot)
                report.add(identity(n), "Non-round through pad or slot", "circular annulus");
            sides.push_back("\"top\"");
            for (size_t i = 1; i + 1 < layers.size(); ++i)
                sides.push_back(quote("inner" + std::to_string(i)));
            sides.push_back("\"bottom\"");
            geometry = "\"shape\":\"circle\",\"layers\":" + array(sides) +
                       ",\"outer_diameter\":" + number(std::min(w, h)) +
                       ",\"hole_diameter\":" + number(drill.number_at(slot ? 2 : 1));
        } else {
            auto copper = atom(n, "layers");
            if (!layers.contains(copper)) throw std::runtime_error("No supported SMD layer");
            sides.push_back(quote(layers.at(copper)));
            geometry = "\"layer\":" + sides.front();
            if (shape == "circle")
                geometry += ",\"shape\":\"circle\",\"radius\":" + number(w / 2);
            else {
                if (shape != "oval" && shape != "rect")
                    report.add(identity(n), "Unsupported SMD shape " + shape, "bounding rectangle");
                auto rot = angle(loc);
                geometry += ",\"shape\":" +
                            quote(shape == "oval" ? "oval"
                                  : rot           ? "rotated_rect"
                                                  : "rect") +
                            ",\"width\":" + number(w) + ",\"height\":" + number(h) +
                            ",\"ccw_rotation\":" + number(rot);
            }
        }
        auto pin = quote(n.atom_at(1));
        auto sp = add("source_port", "\"name\":" + pin + ",\"source_component_id\":" + quote(source));
        auto common = pos + ",\"pcb_component_id\":" + quote(component);
        auto pp = add("pcb_port", common + ",\"layers\":" + array(sides) + ",\"source_port_id\":" + quote(sp));
        add(mode == "smd" ? "pcb_smtpad" : "pcb_plated_hole", common + ",\"pcb_port_id\":" + quote(pp) +
                                                                  ",\"port_hints\":[" + pin + "]," + geometry +
                                                                  connection(n, sp));
    }

    void footprint(const Node& n) {
        const auto& at = child(n, "at");
        auto side = layer(n);
        std::string ref = n.atom_at(1), value = ref;
        audit(n, "at layer", "property pad");
        for (auto prop : n.find_all("property")) {
            auto name = prop->atom_at(1);
            if (name != "Reference" && name != "Value") {
                report.add(identity(*prop), "Unsupported property " + name);
                continue;
            }
            (name == "Reference" ? ref : value) = prop->atom_at(2);
            audit(*prop, "at layer hide");
            if (atom(*prop, "hide") != "yes") report.add(identity(*prop), "Visible property", "value only");
        }
        report.add(identity(n), "Component type and body dimensions unavailable",
                   "generic chip with pad envelope");
        auto source =
            add("source_component", "\"name\":" + quote(ref) + ",\"value\":" + quote(value) +
                                        ",\"footprint\":" + quote(n.atom_at(1)) + ",\"ftype\":\"simple_chip\"");
        auto pads = n.find_all("pad");
        double width = 0, height = 0;
        for (auto p : pads) {
            if (!p->find("at") || !p->find("size")) continue;
            auto [x, y] = position(child(*p, "at"));
            width = std::max(width, 2 * std::abs(x) + child(*p, "size").number_at(1));
            height = std::max(height, 2 * std::abs(y) + child(*p, "size").number_at(2));
        }
        auto component = add("pcb_component", "\"source_component_id\":" + quote(source) + ",\"center\":{" +
                                                  coords(position(at)) + "},\"rotation\":" + number(angle(at)) +
                                                  ",\"layer\":" + quote(side) + ",\"width\":" + number(width) +
                                                  ",\"height\":" + number(height));
        for (auto p : pads) {
            try {
                pad(*p, at, component, source);
            } catch (const std::runtime_error& ex) {
                report.add(identity(*p), ex.what());
            }
        }
    }

    void copper(const Node& n) {
        if (n.head() == "via") {
            audit(n, "at size drill layers net");
            Strings sides;
            const auto& span = child(n, "layers");
            for (size_t i = 1; i < span.size(); ++i) {
                auto name = span.atom_at(i);
                if (!layers.contains(name)) throw std::runtime_error("Unknown via layer " + name);
                sides.push_back(quote(layers.at(name)));
            }
            if (n.size() > 1 && !n.items[1].is_list)
                report.add(identity(n), "Via type " + n.atom_at(1), "diameters and layers only");
            if (span.size() != 3 || span.atom_at(1) != "F.Cu" || span.atom_at(2) != "B.Cu")
                report.add(identity(n), "Nonstandard via span", "layer names only");
            add("pcb_via", coords(position(child(n, "at"))) + ",\"layers\":" + array(sides) +
                               ",\"outer_diameter\":" + number(child(n, "size").number_at(1)) +
                               ",\"hole_diameter\":" + number(child(n, "drill").number_at(1)) + connection(n));
            return;
        }
        auto side = quote(layer(n));
        if (n.head() == "segment") {
            audit(n, "start end width layer net");
            Strings route;
            for (auto end : {"start", "end"})
                route.push_back("{\"route_type\":\"wire\"," + coords(position(child(n, end))) + ",\"width\":" +
                                number(child(n, "width").number_at(1)) + ",\"layer\":" + side + "}");
            add("pcb_trace", "\"route\":" + array(route) + connection(n));
            return;
        }
        audit(n, "layer net net_name", "polygon connect_pads");
        double clearance = 0.3;
        if (auto connect = n.find("connect_pads")) {
            audit(*connect, "clearance");
            if (auto c = connect->find("clearance")) clearance = c->number_at(1);
            if (atom(n, "connect_pads") != "yes")
                report.add(identity(n), "Pad connection policy", "solid connections");
        }
        auto polygons = n.find_all("polygon");
        if (polygons.size() != 1) throw std::runtime_error("Zone needs one editable ring without cutouts");
        audit(*polygons.front(), "", "pts");
        auto points = polygon(*polygons.front());
        add("pcb_copper_pour", "\"shape\":\"polygon\",\"points\":" + json_points(points) + ",\"layer\":" + side +
                                   ",\"clearance\":" + number(clearance) + connection(n));
    }

    void silk(const Node& n) {
        audit(n, "at layer", "effects");
        auto& at = child(n, "at");
        double size = 1;
        if (auto effects = n.find("effects")) {
            audit(*effects, "", "font");
            if (auto font = effects->find("font")) {
                audit(*font, "size");
                const auto& dims = child(*font, "size");
                size = dims.number_at(1);
                if (size != dims.number_at(2)) report.add(identity(n), "Non-square font", "uniform size");
            }
        }
        add("pcb_silkscreen_text", "\"text\":" + quote(n.atom_at(1)) + ",\"anchor_position\":{" +
                                       coords(position(at)) + "},\"ccw_rotation\":" + number(angle(at)) +
                                       ",\"font_size\":" + number(size) +
                                       ",\"anchor_alignment\":\"center\",\"layer\":" +
                                       quote(atom(n, "layer") == "B.SilkS" ? "bottom" : "top"));
    }

    CircuitJsonConversion run(const Node& root) {
        if (root.head() != "kicad_pcb") throw std::invalid_argument("Expected kicad_pcb");
        outline(root);
        for (auto net : root.find_all("net")) {
            auto name = net->atom_at(net->size() > 2 ? 2 : 1);
            if (net->size() > 2) net_codes[net->atom_at(1)] = name;
            if (!name.empty()) register_net(name);
            audit(*net, "");
        }
        for (const auto& n : root.items) {
            if (!n.is_list || listed("version generator generator_version layers general net", n.head()) ||
                atom(n, "layer") == "Edge.Cuts")
                continue;
            try {
                if (n.head() == "footprint")
                    footprint(n);
                else if (listed("segment via zone", n.head()) && !n.find("keepout"))
                    copper(n);
                else if (n.head() == "gr_text" && listed("F.SilkS B.SilkS", atom(n, "layer")))
                    silk(n);
                else
                    report.add(identity(n), "Unsupported KiCad element");
            } catch (const std::runtime_error& ex) {
                report.add(identity(n), ex.what());
            }
        }
        for (const auto& entry : nets) {
            const auto& net = entry.second;
            if (!net.trace.empty())
                rows.push_back("{\"type\":\"source_trace\",\"source_trace_id\":" + quote(net.trace) +
                               ",\"connected_source_net_ids\":[" + quote(net.id) +
                               "],\"connected_source_port_ids\":" + array(net.ports) + "}");
        }
        return {array(rows) + "\n", report.json()};
    }
};
} // namespace

CircuitJsonConversion circuit_json_to_kicad(std::string_view json) {
    Json rows;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(rows, error)) throw std::invalid_argument(error);
    return Import{}.run(rows);
}

CircuitJsonConversion kicad_to_circuit_json(std::string_view board) {
    return Export{}.run(parse_kicad_sexpr(board));
}
} // namespace kr
