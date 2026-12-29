// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/external_schematic_import.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace kr {
namespace {
using Str = std::string;
using View = std::string_view;
using Fields = std::map<Str, Str>;
constexpr std::size_t max_bytes = 4 * 1024 * 1024;
constexpr std::size_t max_pins = 2048;
constexpr std::size_t max_records = 16384;

void require(bool ok, View reason) {
    if (!ok) throw std::invalid_argument("connectivity_loss_blocked: " + Str(reason));
}

Str upper(View s) {
    Str out(s);
    for (auto& c : out)
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return out;
}

Str id(View s) {
    require(!s.empty() && s.size() <= 128 &&
                s.find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+.-/$@#") == View::npos,
            "unsupported identifier");
    return Str(s);
}

Str get(const Fields& fields, const Str& name, Str fallback = {}) {
    auto it = fields.find(name);
    return it == fields.end() ? fallback : it->second;
}

int integer(View s) {
    int n = 0;
    require(!s.empty(), "missing integer");
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    require(ec == std::errc{} && end == s.data() + s.size() && n >= -10000000 && n <= 10000000,
            "invalid coordinate or count");
    return n;
}

Str pin_type(View type) {
    static const Fields types{{"IN", "input"},
                              {"INPUT", "input"},
                              {"OUT", "output"},
                              {"OUTPUT", "output"},
                              {"IO", "bidirectional"},
                              {"INOUT", "bidirectional"},
                              {"BIDIRECTIONAL", "bidirectional"},
                              {"PAS", "passive"},
                              {"PASSIVE", "passive"},
                              {"PWR", "power_in"},
                              {"POWER_IN", "power_in"},
                              {"SUP", "power_out"},
                              {"POWER_OUT", "power_out"},
                              {"OC", "open_collector"},
                              {"HIZ", "tri_state"},
                              {"TRI_STATE", "tri_state"},
                              {"NC", "no_connect"},
                              {"0", "input"},
                              {"1", "bidirectional"},
                              {"2", "output"},
                              {"3", "open_collector"},
                              {"4", "passive"},
                              {"5", "tri_state"},
                              {"6", "open_emitter"},
                              {"7", "power_in"}};
    auto it = types.find(upper(type));
    require(it != types.end(), "unsupported pin direction");
    return it->second;
}

struct Part {
    Str value;
    std::vector<SchematicLibPin> pins;
    std::set<Str> numbers;
};

struct Design {
    std::map<Str, Part> parts;
    PinNetGraph graph;
    std::set<Str> power;
    std::vector<Str> losses;
    bool library = false;
    std::size_t count = 0;

    void loss(View what) {
        require(losses.size() < max_records, "too many losses");
        losses.push_back(id(what));
    }
    void part(const Str& ref, const Str& value) {
        require(parts.size() < 512 && parts.try_emplace(id(ref)).second, "duplicate or excessive components");
        parts.at(ref).value = id(value);
    }
    void pin(const Str& ref, const Str& number, const Str& name, const Str& type) {
        require(++count <= max_pins && parts.contains(ref), "missing part or pin limit");
        auto& part = parts.at(ref);
        require(part.numbers.insert(id(number)).second, "duplicate pin");
        SchematicLibPin pin;
        pin.number = number;
        pin.name = id(name);
        pin.electrical_type = pin_type(type);
        pin.at_x_mm = -5.08;
        pin.at_y_mm = -2.54 * static_cast<double>(part.pins.size());
        part.pins.push_back(pin);
        if (!library) graph[{ref, number}] = "";
    }
    void connect(const ExternalPin& key, const Str& net) {
        require(graph.contains(key) && graph.at(key).empty(), "unknown or multiply assigned pin");
        graph.at(key) = id(net);
    }
};

// Resolve source geometry before re-laying out symbols. A bare crossing is not a
// junction. Only an endpoint, pin, label or explicit junction splits a segment.
using Point = std::pair<int, int>;
struct Geometry {
    std::map<Point, Point> parent;
    std::vector<std::pair<Point, Point>> wires;
    std::map<ExternalPin, Point> pins;
    std::vector<std::pair<Point, Str>> labels;
    Point root(Point p) {
        while (parent.at(p) != p) {
            parent.at(p) = parent.at(parent.at(p));
            p = parent.at(p);
        }
        return p;
    }
    void wire(Point a, Point b) {
        require(a != b && wires.size() < 4096, "invalid wire");
        wires.emplace_back(a, b);
        parent.emplace(a, a);
        parent.emplace(b, b);
    }
    void finish(Design& d) {
        require(!d.library || (labels.empty() && parent.empty()), "wiring in library");
        if (d.library) return;
        for (const auto& [key, p] : pins) parent.emplace(p, p);
        for (const auto& [p, name] : labels) parent.emplace(p, p);
        require(parent.size() <= 8192 && parent.size() * wires.size() <= 12000000, "geometry limit");
        for (auto [a, b] : wires) {
            for (const auto& [p, unused] : parent) {
                auto inside = [](int v, int x, int y) { return v >= std::min(x, y) && v <= std::max(x, y); };
                if (inside(p.first, a.first, b.first) && inside(p.second, a.second, b.second) &&
                    std::int64_t(p.first - a.first) * (b.second - a.second) ==
                        std::int64_t(p.second - a.second) * (b.first - a.first))
                    parent.at(root(p)) = root(a);
            }
        }
        std::map<Point, Str> names;
        std::set<Str> taken;
        for (const auto& [p, name] : labels) {
            auto [it, inserted] = names.emplace(root(p), id(name));
            require(inserted || it->second == name, "conflicting labels");
            taken.insert(name);
        }
        std::map<Point, int> counts;
        for (const auto& [key, p] : pins) ++counts[root(p)];
        int serial = 0;
        for (const auto& [key, p] : pins) {
            Point r = root(p);
            if (counts[r] > 1 && !names.contains(r)) {
                Str generated;
                do {
                    generated = "Imported_" + std::to_string(++serial);
                } while (!taken.insert(generated).second);
                names[r] = generated;
            }
            if (names.contains(r)) d.connect(key, names.at(r));
        }
        for (const auto& [r, name] : names) require(counts.contains(r), "unbound label");
        for (const auto& [a, b] : wires) {
            Point r = root(a);
            require(counts.contains(r), "unbound wire");
            require(counts.at(r) > 1 || names.contains(r), "unlabelled dangling wire");
        }
        if (!wires.empty()) d.loss("wire_geometry");
        if (serial > 0) d.loss("generated_net_names");
    }
};

View take(View& s, char delimiter) {
    auto n = s.find(delimiter);
    auto token = s.substr(0, n);
    s.remove_prefix(n == View::npos ? s.size() : n + 1);
    return token;
}

void json_records(View input, Design& d) {
    Geometry geom;
    std::size_t line = 0;
    while (!input.empty()) {
        auto row = take(input, '\n');
        require(++line <= max_records && row.size() <= 65536, "record limit");
        detail::JsonValue record;
        Str error;
        require(detail::StrictJsonParser(row).parse(record, error) && !record.arr_val.empty(),
                "invalid JSON record");
        const auto& fields = record.arr_val;
        auto field = [&](std::size_t i) -> Str {
            require(i < fields.size(), "short record");
            const auto& f = fields[i];
            if (f.is_int) return std::to_string(f.int_val);
            require(f.kind == detail::JsonValue::Kind::String, "invalid field");
            return f.str_val;
        };
        auto point = [&](std::size_t i) { return Point{integer(field(i)), integer(field(i + 1))}; };
        Str tag = field(0);
        auto size = [&](std::size_t n) { require(fields.size() == n, "invalid record length"); };
        if (line == 1) {
            size(2);
            require(tag == "HEAD" && (field(1) == "SCH" || field(1) == "SYMBOL"), "unsupported document");
            if (field(1) == "SYMBOL")
                d.library = true;
            else
                require(!d.library, "wrong library type");
        } else if (tag == "COMPONENT") {
            size(3);
            d.part(field(1), field(2));
        } else if (tag == "PIN") {
            size(7);
            d.pin(field(1), field(2), field(3), field(4));
            geom.pins[{field(1), field(2)}] = point(5);
        } else if (tag == "WIRE") {
            require(fields.size() >= 5 && fields.size() % 2 == 1, "bad polyline");
            for (std::size_t i = 3; i < fields.size(); i += 2) geom.wire(point(i - 2), point(i));
        } else if (tag == "NETLABEL" || tag == "POWER") {
            size(4);
            geom.labels.emplace_back(point(2), field(1));
            if (tag == "POWER") d.power.insert(field(1));
        } else if (tag == "JUNCTION") {
            size(3);
            Point p = point(1);
            geom.parent.emplace(p, p);
            d.loss("junction");
        } else if (tag == "ATTR") {
            size(4);
            require(d.parts.contains(field(1)), "attribute owner");
            if (field(2) == "Value")
                d.parts.at(field(1)).value = id(field(3));
            else {
                require(field(2) == "Comment" || field(2) == "Simulation", "unsupported attribute");
                d.loss(field(2));
            }
        } else if (tag == "BUS") {
            // Only a graphical spine without member or tap records.
            size(5);
            require(point(1) != point(3), "invalid bus");
            d.loss("bus_spine");
        } else {
            require(tag == "BEZIER" || tag == "SIMULATION", "unknown record");
            d.loss(tag);
        }
    }
    geom.finish(d);
}

View frame(View& input) {
    require(input.size() >= 4, "short record header");
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i) n |= std::uint32_t(static_cast<unsigned char>(input[i])) << (8 * i);
    input.remove_prefix(4);
    require(n && n <= 65536 && n <= input.size(), "bad frame length");
    auto row = input.substr(0, n);
    input.remove_prefix(n);
    if (row.ends_with('\0')) row.remove_suffix(1);
    return row;
}

void pipe_records(View input, bool binary, Design& d) {
    Geometry geom;
    std::vector<Fields> records;
    std::map<int, Str> refs;
    while (!input.empty()) {
        auto row = binary ? frame(input) : take(input, '\n');
        if (row.ends_with('\r')) row.remove_suffix(1);
        require(records.size() < max_records && row.size() <= 65536 && row.starts_with('|') &&
                    row.find_first_of(View("\0\r\n", 3)) == View::npos,
                "invalid record");
        row.remove_prefix(1);
        Fields f;
        while (!row.empty()) {
            auto field = take(row, '|');
            require(field.find('=') != View::npos && f.size() < 256, "bad field");
            auto name = take(field, '=');
            require(f.emplace(upper(id(name)), Str(field)).second, "duplicate field");
        }
        // Positions in these streams are exact integers. Unsupported pin
        // overrides, hidden nets and unknown fields cannot be rounded away.
        static const std::set<Str> fields{
            "RECORD",        "OWNER",      "OWNERINDEX", "DESIGNATOR", "LIBREFERENCE",    "NAME",
            "TEXT",          "LOCATION.X", "LOCATION.Y", "PINLENGTH",  "PINCONGLOMERATE", "ISHIDDEN",
            "LOCATIONCOUNT", "ELECTRICAL"};
        for (const auto& [key, value] : f) {
            if (fields.contains(key)) continue;
            if (key.ends_with("_FRAC")) {
                require(value == "0", "fractional coordinate");
            } else if (get(f, "RECORD") == "27" && (key.front() == 'X' || key.front() == 'Y')) {
                int index = integer(View(key).substr(1));
                require(index > 0 && index <= integer(get(f, "LOCATIONCOUNT", "2")), "unexpected vertex");
            } else {
                require(key == "COLOR" || key == "LINEWIDTH" || key == "FONTID" || key == "ORIENTATION" ||
                            key == "UNIQUEID",
                        "unsupported record field");
                d.loss(key);
            }
        }
        require(!f.contains("OWNER") || !f.contains("OWNERINDEX"), "ambiguous owner");
        if (get(f, "RECORD") == "1") {
            auto ref = get(f, "DESIGNATOR", d.library ? get(f, "LIBREFERENCE") : "");
            refs[static_cast<int>(records.size())] = ref;
        } else if (get(f, "RECORD") == "34") {
            int owner = integer(get(f, "OWNERINDEX"));
            require(refs.contains(owner) && refs.at(owner).empty(), "invalid designator owner");
            refs.at(owner) = id(get(f, "TEXT"));
        }
        records.push_back(std::move(f));
    }
    for (const auto& [index, ref] : refs) d.part(ref, get(records[index], "LIBREFERENCE", ref));
    for (const auto& f : records) {
        Str code = get(f, "RECORD");
        auto point = [&]() { return Point{integer(get(f, "LOCATION.X")), integer(get(f, "LOCATION.Y"))}; };
        auto owner = [&]() {
            if (f.contains("OWNER")) return id(get(f, "OWNER"));
            int index = integer(get(f, "OWNERINDEX"));
            require(refs.contains(index), "unknown owner");
            return refs.at(index);
        };
        if (code == "1" || code == "34") continue;
        if (code == "2") {
            require(get(f, "ISHIDDEN", "F") == "F", "implicit pin tie");
            auto ref = owner(), number = get(f, "DESIGNATOR");
            d.pin(ref, number, get(f, "NAME", number), get(f, "ELECTRICAL", "4"));
            Point p = point();
            int flags = integer(get(f, "PINCONGLOMERATE", "0"));
            int length = integer(get(f, "PINLENGTH", "0"));
            require(length >= 0 && flags >= 0 && !(flags & 4), "hidden pin");
            switch (flags & 3) {
            case 0:
                p.first += length;
                break;
            case 1:
                p.second += length;
                break;
            case 2:
                p.first -= length;
                break;
            case 3:
                p.second -= length;
                break;
            }
            geom.pins[{ref, number}] = p;
        } else if (code == "27") {
            int n = integer(get(f, "LOCATIONCOUNT", "2"));
            require(n >= 2 && n <= 127, "invalid path length");
            auto vertex = [&](int i) {
                auto suffix = std::to_string(i);
                return Point{integer(get(f, "X" + suffix)), integer(get(f, "Y" + suffix))};
            };
            for (int i = 2; i <= n; ++i) geom.wire(vertex(i - 1), vertex(i));
        } else if (code == "25" || code == "17") {
            geom.labels.emplace_back(point(), get(f, "TEXT"));
            if (code == "17") d.power.insert(get(f, "TEXT"));
        } else if (code == "29") {
            auto p = point();
            geom.parent.emplace(p, p);
            d.loss("junction");
        } else if (code == "41") {
            auto ref = owner();
            require(d.parts.contains(ref), "unknown parameter owner");
            if (get(f, "NAME") == "Comment")
                d.parts.at(ref).value = id(get(f, "TEXT"));
            else
                d.loss("parameter_" + get(f, "NAME"));
        } else if (code == "16") {
            require(false, "sheet entry requires child sheet");
        } else {
            require(code == "5" || code == "6" || code == "14", "unsupported electrical record");
            d.loss("graphic_" + code);
        }
    }
    geom.finish(d);
}

// A restricted XML grammar. There is no entity resolver, DTD, external input,
// processing instruction (except the leading declaration), or implicit recovery.
struct Element {
    Str tag;
    Fields attrs;
    std::vector<Element> children;
    Str attr(const Str& key, Str fallback = {}) const { return get(attrs, key, fallback); }
    std::vector<const Element*> all(View tag_name) const {
        std::vector<const Element*> out;
        for (const auto& c : children)
            if (c.tag == tag_name) out.push_back(&c);
        return out;
    }
    const Element* one(View name) const {
        auto found = all(name);
        require(found.size() <= 1, "duplicate XML section");
        return found.empty() ? nullptr : found.front();
    }
    std::vector<const Element*> group(View container, View name) const {
        if (auto e = one(container)) return e->all(name);
        return {};
    }
};

struct XmlReader {
    View in;
    std::size_t count = 0;
    void space() {
        while (!in.empty() && detail::is_ascii_space(in.front())) in.remove_prefix(1);
    }
    bool consume(View s) {
        if (!in.starts_with(s)) return false;
        in.remove_prefix(s.size());
        return true;
    }
    Str name() {
        auto n = in.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.");
        require(n > 0 && n <= 128, "bad XML name");
        Str key(in.substr(0, n));
        in.remove_prefix(n);
        return key;
    }
    Element read(int depth = 0) {
        require(depth <= 48 && ++count <= max_records && consume("<"), "XML depth, size or syntax");
        Element e;
        e.tag = name();
        for (;;) {
            space();
            if (consume("/>")) return e;
            if (consume(">")) break;
            auto key = name();
            space();
            require(consume("="), "XML attribute");
            space();
            require(!in.empty() && (in.front() == '"' || in.front() == '\''), "unquoted XML attribute");
            char q = in.front();
            in.remove_prefix(1);
            auto end = in.find(q);
            require(end <= 4096 && e.attrs.size() < 64 && in.substr(0, end).find('<') == View::npos &&
                        e.attrs.emplace(key, Str(in.substr(0, end))).second,
                    "invalid XML attribute");
            in.remove_prefix(end + 1);
        }
        for (;;) {
            space();
            if (consume("</")) {
                require(name() == e.tag, "mismatched tag");
                space();
                require(consume(">"), "unclosed tag");
                return e;
            }
            if (consume("<!--")) {
                auto end = in.find("-->");
                require(end != View::npos, "unclosed comment");
                in.remove_prefix(end + 3);
            } else if (in.starts_with('<')) {
                e.children.push_back(read(depth + 1));
            } else {
                require(e.tag == "description" || e.tag == "text", "unexpected text");
                require(in.find('<') != View::npos, "truncated text");
                in.remove_prefix(in.find('<'));
            }
        }
    }
    Element document() {
        require(in.find('\0') == View::npos && in.find('&') == View::npos &&
                    in.find("<!DOCTYPE") == View::npos,
                "XML entities and DTDs refused");
        if (consume("<?xml ")) {
            auto end = in.find("?>");
            require(end <= 256, "truncated declaration");
            in.remove_prefix(end + 2);
            space();
        }
        auto root = read();
        space();
        require(in.empty(), "trailing XML");
        return root;
    }
};

// Check parentage too. A recognized pinref under an unknown container must
// never be mistaken for ignorable artwork.
void xml_metadata(const Element& e, Design& d) {
    static const std::set<Str> electrical{"part",    "parts", "sheet", "sheets",  "gate",   "instance",
                                          "symbol",  "pin",   "net",   "segment", "pinref", "junction",
                                          "connect", "port",  "bus",   "entry",   "supply"};
    require(!electrical.contains(e.tag), "misplaced electrical element");
    d.loss(e.tag);
    for (const auto& child : e.children) xml_metadata(child, d);
}

void xml_check(const Element& e, Design& d) {
    static const std::map<Str, std::set<Str>> schema{{"drawing", {"schematic", "library"}},
                                                     {"schematic", {"libraries", "parts", "sheets"}},
                                                     {"libraries", {"library"}},
                                                     {"library", {"symbols", "devicesets"}},
                                                     {"symbols", {"symbol"}},
                                                     {"symbol", {"pin"}},
                                                     {"devicesets", {"deviceset"}},
                                                     {"deviceset", {"gates", "devices", "symbols"}},
                                                     {"gates", {"gate"}},
                                                     {"devices", {"device"}},
                                                     {"device", {"connects"}},
                                                     {"connects", {"connect"}},
                                                     {"parts", {"part"}},
                                                     {"sheets", {"sheet"}},
                                                     {"sheet", {"instances", "nets"}},
                                                     {"instances", {"instance"}},
                                                     {"nets", {"net"}},
                                                     {"net", {"segment"}},
                                                     {"segment", {"pinref", "wire", "label", "junction"}}};
    static const std::set<Str> metadata{
        "description", "text",   "rectangle", "polygon",  "circle", "bezier",   "simulation",   "attribute",
        "classes",     "layers", "grid",      "settings", "plain",  "packages", "technologies", "busses"};
    static const std::set<Str> structural{"version",   "name",    "library", "deviceset", "device", "value",
                                          "number",    "part",    "gate",    "pin",       "pad",    "symbol",
                                          "direction", "visible", "rot",     "x",         "y",      "x1",
                                          "y1",        "x2",      "y2"};
    for (const auto& [key, value] : e.attrs) {
        if (structural.contains(key)) continue;
        require(key == "length" || key == "swaplevel" || key == "width" || key == "layer" || key == "class" ||
                    key == "prefix" || key == "package" || key == "size" || key == "technology" ||
                    key == "addlevel" || key == "uservalue" || key == "offset" || key == "function" ||
                    key == "curve",
                "unsupported XML attribute");
        d.loss(e.tag + "." + key);
    }
    for (const auto& c : e.children) {
        if (metadata.contains(c.tag) || (c.tag == "wire" && e.tag == "symbol")) {
            require(c.tag != "busses" || c.children.empty(), "unsupported bus members");
            xml_metadata(c, d);
        } else {
            require(schema.contains(e.tag) && schema.at(e.tag).contains(c.tag), "unsupported XML construct");
            xml_check(c, d);
        }
    }
}

void xml_document(View input, Design& d) {
    auto root = XmlReader{input}.document();
    const Element* body = &root;
    if (auto drawing = root.one("drawing")) {
        auto version = root.attr("version");
        require(root.children.size() == 1 && (version == "7" || version.starts_with("7.") ||
                                              version.starts_with("8.") || version.starts_with("9.")),
                "unsupported drawing version");
        body = drawing;
    }
    xml_check(*body, d);
    if (body->tag == "drawing") {
        auto sch = body->one("schematic"), lib = body->one("library");
        require((sch != nullptr) != (lib != nullptr), "ambiguous drawing");
        body = sch ? sch : lib;
    }
    d.library = body->tag == "library";
    require(d.library || body->tag == "schematic", "missing schematic");
    std::map<ExternalPin, const Element*> sets, symbols;
    auto libraries = body->group("libraries", "library");
    if (d.library) libraries.push_back(body);
    for (auto lib : libraries) {
        Str key = lib->attr("name");
        auto add_symbols = [&](const Element& parent) {
            for (auto sym : parent.group("symbols", "symbol")) {
                auto name = id(sym->attr("name"));
                require(symbols.emplace(ExternalPin{key, name}, sym).second, "duplicate symbol");
                if (d.library) {
                    d.part(name, name);
                    for (auto p : sym->all("pin")) {
                        require(p->attr("visible") != "off", "hidden library pin");
                        d.pin(name, p->attr("number", p->attr("name")), p->attr("name"),
                              p->attr("direction", "io"));
                    }
                }
            }
        };
        add_symbols(*lib);
        for (auto set : lib->group("devicesets", "deviceset")) {
            require(sets.emplace(ExternalPin{key, id(set->attr("name"))}, set).second,
                    "duplicate device set");
            add_symbols(*set);
        }
    }
    if (d.library) {
        if (!sets.empty()) d.loss("device_variants");
        return;
    }
    std::map<Str, const Element*> parts;
    for (auto part : body->group("parts", "part")) {
        auto ref = part->attr("name");
        d.part(ref, part->attr("value", part->attr("deviceset")));
        parts[ref] = part;
    }
    using Contact = std::tuple<Str, Str, Str>;
    std::map<Contact, Str> numbers;
    auto sheets = body->group("sheets", "sheet");
    if (sheets.size() > 1) d.loss("flattened_sheets");
    std::size_t visits = 0;
    std::set<ExternalPin> placed;
    std::set<ExternalPin> expected_gates;
    for (auto sheet : sheets)
        for (auto inst : sheet->group("instances", "instance")) {
            auto ref = inst->attr("part"), gate = inst->attr("gate");
            require(parts.contains(ref) && placed.emplace(ref, gate).second,
                    "missing part or duplicate gate");
            auto part = parts.at(ref);
            Str lib = part->attr("library"), symbol = part->attr("deviceset");
            Fields pad_map;
            if (auto it = sets.find({lib, symbol}); it != sets.end()) {
                auto set = it->second;
                auto gates = set->group("gates", "gate");
                std::set<Str> gate_names;
                for (auto g : gates) {
                    require(++visits <= 100000, "device expansion limit");
                    auto gname = id(g->attr("name"));
                    require(gate_names.insert(gname).second, "duplicate gate");
                    expected_gates.emplace(ref, gname);
                    if (gname == gate) symbol = g->attr("symbol");
                }
                require(gates.empty() || gate_names.contains(gate), "unknown gate");
                auto devices = set->group("devices", "device");
                bool matched = false;
                for (auto device : devices) {
                    require(++visits <= 100000, "device expansion limit");
                    if (device->attr("name") != part->attr("device")) continue;
                    require(!matched, "duplicate device");
                    matched = true;
                    auto links = device->group("connects", "connect");
                    for (auto link : links) {
                        require(++visits <= 100000, "device expansion limit");
                        require(gates.empty() ? link->attr("gate") == gate
                                              : gate_names.contains(link->attr("gate")),
                                "orphan pad");
                        if (link->attr("gate") == gate)
                            require(pad_map.emplace(link->attr("pin"), id(link->attr("pad"))).second,
                                    "duplicate pad mapping");
                    }
                    require(links.empty() || !pad_map.empty(), "unmapped gate");
                }
                require(devices.empty() || matched, "unknown device");
            }
            require(symbols.contains({lib, symbol}), "missing symbol");
            auto contacts = symbols.at({lib, symbol})->all("pin");
            require(!contacts.empty() && (pad_map.empty() || pad_map.size() == contacts.size()),
                    "incomplete pad map");
            for (auto p : contacts) {
                auto name = p->attr("name");
                require(p->attr("visible") != "off" && (pad_map.empty() || pad_map.contains(name)),
                        "hidden or unmapped pin");
                Str number = get(pad_map, name, p->attr("number", name));
                d.pin(ref, number, name, p->attr("direction", "io"));
                require(numbers.emplace(Contact{ref, gate, name}, number).second, "duplicate pin name");
            }
            if (inst->attrs.contains("rot")) d.loss("rotation");
            if (!pad_map.empty()) d.loss("device_mapping_flattened");
        }
    for (const auto& key : expected_gates) require(placed.contains(key), "unplaced gate");
    if (placed.size() != parts.size()) d.loss("gates_combined");
    for (auto sheet : sheets)
        for (auto net : sheet->group("nets", "net")) {
            auto name = id(net->attr("name"));
            bool bound = false;
            for (auto seg : net->all("segment")) {
                for (auto pin : seg->all("pinref")) {
                    Str ref = pin->attr("part");
                    Contact key{ref, pin->attr("gate"), pin->attr("pin")};
                    require(numbers.contains(key), "unresolved pinref");
                    d.connect({ref, numbers.at(key)}, name);
                    bound = true;
                }
                for (const auto& item : seg->children)
                    if (item.tag != "pinref") d.loss(item.tag);
            }
            require(bound, "empty net");
        }
    for (const auto& [ref, part] : d.parts)
        for (const auto& pin : part.pins) {
            if (pin.electrical_type == "power_in" || pin.electrical_type == "power_out")
                require(!d.graph.at({ref, pin.number}).empty(), "implicit supply connection");
        }
}

using Node = KiCadSExpr;
const Node* one(const Node& n, View tag, bool required = true) {
    auto list = n.find_all(tag);
    require(list.size() == 1 || (!required && list.empty()), "missing or repeated clause");
    return list.empty() ? nullptr : list.front();
}

void edif_check(Node& n, Design& d, View parent = {}) {
    static const std::map<Str, std::set<Str>> allowed{
        {"", {"EDIF"}},
        {"EDIF", {"EDIFVERSION", "LIBRARY", "EXTERNAL", "DESIGN"}},
        {"DESIGN", {"CELLREF"}},
        {"LIBRARY", {"CELL"}},
        {"EXTERNAL", {"CELL"}},
        {"CELL", {"VIEW", "INTERFACE", "CONTENTS"}},
        {"VIEW", {"INTERFACE", "CONTENTS"}},
        {"INTERFACE", {"PORT"}},
        {"PORT", {"DIRECTION"}},
        {"CONTENTS", {"INSTANCE", "NET"}},
        {"INSTANCE", {"VIEWREF", "CELLREF"}},
        {"VIEWREF", {"CELLREF"}},
        {"CELLREF", {"LIBRARYREF"}},
        {"NET", {"JOINED"}},
        {"JOINED", {"PORTREF"}},
        {"PORTREF", {"INSTANCEREF"}}};
    static const std::set<Str> metadata{"EDIFLEVEL", "KEYWORDMAP", "STATUS",   "TECHNOLOGY",
                                        "CELLTYPE",  "VIEWTYPE",   "PROPERTY", "COMMENT",
                                        "TRANSFORM", "FIGURE",     "SIMULATE"};
    require(!n.items.front().is_list && !n.items.front().quoted, "invalid keyword");
    auto& head = n.items.at(0).atom;
    head = upper(head);
    if (metadata.contains(head)) {
        d.loss(head);
        return;
    }
    require(allowed.contains(Str(parent)) && allowed.at(Str(parent)).contains(head),
            "unsupported EDIF clause");
    std::size_t first = (head == "CONTENTS" || head == "INTERFACE" || head == "JOINED") ? 1 : 2;
    if (head == "EDIFVERSION") first = 4;
    require(n.size() >= first, "truncated EDIF");
    for (std::size_t i = 1; i < first; ++i) id(n.atom_at(i));
    for (std::size_t i = first; i < n.size(); ++i) {
        require(n.items[i].is_list && n.items[i].size() > 0, "invalid EDIF child");
        edif_check(n.items[i], d, head);
    }
}

void edif(View input, Design& d) {
    // Preflight even ignored metadata before constructing the generic AST.
    require(input.find('#') == View::npos && std::count(input.begin(), input.end(), '(') <= 65536 &&
                input.size() <= 1024 * 1024,
            "unsupported EDIF token or size");
    Node root = parse_kicad_sexpr(input);
    require(root.size() > 0, "empty document");
    edif_check(root, d);
    require(root.head() == "EDIF", "expected EDIF");
    auto version = one(root, "EDIFVERSION");
    require(version->atom_at(1) == "2" && version->atom_at(2) == "0" && version->atom_at(3) == "0",
            "unsupported version");
    using Cell = std::pair<Str, Str>;
    std::map<Cell, const Node*> views;
    const Node* top = nullptr;
    Cell top_id;
    for (auto kind : {"LIBRARY", "EXTERNAL"})
        for (auto lib : root.find_all(kind)) {
            for (auto cell : lib->find_all("CELL")) {
                Cell key{upper(lib->atom_at(1)), upper(cell->atom_at(1))};
                auto view = one(*cell, "VIEW", false);
                if (view)
                    require(!cell->find("INTERFACE") && !cell->find("CONTENTS"), "mixed views");
                else
                    view = cell;
                require(views.emplace(key, view).second, "duplicate cell");
                if (auto contents = one(*view, "CONTENTS", false)) {
                    require(!top, "hierarchical contents");
                    top = contents;
                    top_id = key;
                    auto iface = one(*view, "INTERFACE", false);
                    require(!iface || !iface->find("PORT"), "top ports need hierarchy");
                }
            }
        }
    require(top, "no design contents");
    auto resolve = [&](const Node& ref) {
        auto lib = one(ref, "LIBRARYREF", false);
        return Cell{lib ? upper(lib->atom_at(1)) : top_id.first, upper(ref.atom_at(1))};
    };
    if (auto design = one(root, "DESIGN", false))
        require(resolve(*one(*design, "CELLREF")) == top_id, "wrong top cell");
    std::map<ExternalPin, ExternalPin> pins;
    std::set<Str> refs, nets;
    d.loss("port_identifiers_as_pin_numbers");
    for (auto inst : top->find_all("INSTANCE")) {
        auto vr = one(*inst, "VIEWREF", false);
        require(!vr || !inst->find("CELLREF"), "ambiguous instance");
        auto cell = resolve(*one(vr ? *vr : *inst, "CELLREF"));
        require(views.contains(cell) && cell != top_id, "missing cell");
        auto view = views.at(cell);
        require(!vr || (view->head() == "VIEW" && upper(vr->atom_at(1)) == upper(view->atom_at(1))),
                "missing view");
        auto ref = inst->atom_at(1);
        require(refs.insert(upper(ref)).second, "duplicate instance");
        d.part(ref, cell.second);
        for (auto port : one(*view, "INTERFACE")->find_all("PORT")) {
            auto dir = one(*port, "DIRECTION", false);
            auto name = port->atom_at(1);
            d.pin(ref, name, name, dir ? dir->atom_at(1) : "passive");
            require(pins.emplace(ExternalPin{upper(ref), upper(name)}, ExternalPin{ref, name}).second,
                    "duplicate port");
        }
    }
    for (auto net : top->find_all("NET")) {
        auto name = net->atom_at(1);
        auto joined = one(*net, "JOINED")->find_all("PORTREF");
        require(!joined.empty() && nets.insert(upper(name)).second, "empty or duplicate net");
        for (auto port : joined) {
            ExternalPin key{upper(one(*port, "INSTANCEREF")->atom_at(1)), upper(port->atom_at(1))};
            require(pins.contains(key), "unknown port");
            d.connect(pins.at(key), name);
        }
    }
}

// Serialize the very same definitions used for netlist read-back. Strip only
// the embedded library nickname, leaving nested unit names and graphics intact.
Str standalone(const Str& sheet, const Design& d) {
    auto root = parse_kicad_sexpr(sheet);
    Str out = "(kicad_symbol_lib (version 20251024) (generator hyperroute)\n";
    for (auto sym : one(root, "lib_symbols")->find_all("symbol")) {
        const auto& name = sym->items.at(1);
        if (!name.atom.starts_with("Imported:")) continue;
        out += "(symbol " + quote_kicad_string(name.atom.substr(9)) +
               sheet.substr(name.byte_end, sym->byte_end - name.byte_end) + "\n";
    }
    out += ")\n";
    // Library documents have no instances. Verify their physical pins even
    // when both placed-pin graphs are empty.
    auto library = parse_kicad_sexpr(out);
    std::set<ExternalPin> remaining;
    for (const auto& [name, part] : d.parts)
        for (const auto& pin : part.pins) remaining.emplace(name, pin.number);
    for (auto symbol : library.find_all("symbol"))
        for (auto unit : symbol->find_all("symbol"))
            for (auto pin : unit->find_all("pin"))
                require(remaining.erase({symbol->atom_at(1), one(*pin, "number")->atom_at(1)}) == 1,
                        "unexpected library pin");
    require(remaining.empty(), "lost library pin");
    return out;
}

Str emit(Design& d) {
    require(!d.parts.empty(), "no components");
    SchematicProjectSpec project;
    auto& sheet = project.root_sheet;
    std::size_t row = 0, column = 0;
    if (d.count + 4 * d.parts.size() > 64) sheet.paper = "A0";
    std::set<Str> flagged;
    for (auto& [ref, part] : d.parts) {
        require(!part.pins.empty(), "component without pins");
        SchematicLibSymbol lib;
        lib.lib_id = "Imported:" + ref;
        lib.default_value = part.value;
        lib.pins = part.pins;
        lib.rectangles.push_back({-2.54, 1.27, 10.16, part.pins.back().at_y_mm - 1.27});
        sheet.lib_symbols.push_back(lib);
        if (d.library) continue;
        SchematicSymbol placed;
        placed.reference = ref;
        placed.value = part.value;
        placed.lib_id = lib.lib_id;
        if (row + part.pins.size() > 300) {
            row = 0;
            ++column;
        }
        require(part.pins.size() <= 300 && column < 14, "symbol too large for sheet");
        placed.x_mm = 40.64 + 76.2 * static_cast<double>(column);
        placed.y_mm = 20.32 + 2.54 * static_cast<double>(row);
        row += part.pins.size() + 4;
        sheet.symbols.push_back(placed);
        for (const auto& pin : part.pins) {
            auto net = d.graph.at({ref, pin.number});
            double x = placed.x_mm + pin.at_x_mm, y = placed.y_mm - pin.at_y_mm;
            if (net.empty()) {
                sheet.no_connects.push_back({x, y, {}});
                continue;
            }
            require(pin.electrical_type != "no_connect", "connected NC pin");
            SchematicWire w;
            w.x1_mm = x;
            w.x2_mm = x - 5.08;
            w.y1_mm = w.y2_mm = y;
            sheet.wires.push_back(w);
            SchematicLabel label;
            label.text = net;
            label.x_mm = w.x2_mm;
            label.y_mm = y;
            sheet.labels.push_back(label);
            if (d.power.contains(net) && flagged.insert(net).second) {
                SchematicSymbol flag;
                flag.reference = "#FLG" + std::to_string(flagged.size());
                flag.lib_id = "power:PWR_FLAG";
                flag.x_mm = w.x2_mm;
                flag.y_mm = y;
                flag.on_board = flag.in_bom = false;
                sheet.symbols.push_back(flag);
            }
        }
    }
    d.loss("redrawn_on_grid");
    if (!flagged.empty()) d.loss("power_port_as_flag");
    return generate_schematic_project(project).front().content;
}
} // namespace

bool PinNetIsomorphismChecker::equivalent(const PinNetGraph& source, const PinNetGraph& target) {
    if (source.size() != target.size()) return false;
    Fields forward, reverse;
    for (const auto& [key, a] : source) {
        auto it = target.find(key);
        if (it == target.end()) return false;
        const auto& b = it->second;
        if (a.empty() != b.empty()) return false;
        if (a.empty()) continue;
        if (forward.emplace(a, b).first->second != b || reverse.emplace(b, a).first->second != a)
            return false;
    }
    return true;
}

PinNetGraph PinNetIsomorphismChecker::extract(View schematic) {
    require(schematic.size() <= 16 * 1024 * 1024, "output size");
    // The netlist extractor derives pins from definitions. Check the
    // instance pin records separately so deleting one cannot pass unnoticed.
    auto root = parse_kicad_sexpr(schematic);
    require(root.head() == "kicad_sch" && !root.find("sheet") && root.find_all("wire").size() <= max_pins,
            "expected a flat emitted sheet");
    std::set<ExternalPin> instances;
    for (auto item : root.find_all("symbol")) {
        auto library = one(*item, "lib_id")->atom_at(1);
        if (library == "power:PWR_FLAG") continue;
        Str ref;
        for (auto prop : item->find_all("property"))
            if (prop->atom_at(1) == "Reference") ref = prop->atom_at(2);
        require(!ref.empty(), "missing reference");
        for (auto pin : item->find_all("pin"))
            require(instances.size() < max_pins && instances.emplace(ref, pin->atom_at(1)).second,
                    "duplicate placed pin");
    }
    auto netlist =
        extract_schematic_netlist_memory("schematic.kicad_sch", {{"schematic.kicad_sch", Str(schematic)}});
    PinNetGraph pins;
    for (const auto& comp : netlist.components)
        for (const auto& pin : comp.pins)
            require(instances.erase({comp.reference, pin.number}) == 1 &&
                        pins.emplace(ExternalPin{comp.reference, pin.number}, pin.net_name).second,
                    "missing or duplicate output pin");
    require(instances.empty(), "unknown instance pin");
    return pins;
}

ExternalSchematicImport ExternalSchematicImporter::import_memory(View bytes, View file_name) {
    require(!bytes.empty() && bytes.size() <= max_bytes && file_name.size() <= 4096, "input size");
    ExternalSchematicImport out;
    Design d;
    auto name = upper(file_name);
    d.library = name.ends_with(".SCHLIB") || name.ends_with(".ESYM");
    View input = bytes;
    while (!input.empty() && detail::is_ascii_space(input.front())) input.remove_prefix(1);
    try {
        // A little-endian length can itself start with '<', '[' or '|'.
        if (bytes.size() >= 5 && bytes[3] == '\0' && bytes[4] == '|') {
            out.format = "framed_records";
            pipe_records(bytes, true, d);
        } else if (input.starts_with('<')) {
            out.format = "xml";
            xml_document(input, d);
        } else if (input.starts_with('[')) {
            out.format = "json_lines";
            json_records(input, d);
        } else if (input.starts_with('(')) {
            out.format = "edif_2_0_0";
            edif(input, d);
        } else {
            require(input.starts_with('|'), "unknown stream");
            out.format = "pipe_records";
            pipe_records(input, false, d);
        }
    } catch (const ParseError& e) {
        throw std::invalid_argument("connectivity_loss_blocked: " + Str(e.what()));
    }
    out.schematic = emit(d);
    out.symbol_library = standalone(out.schematic, d);
    out.source_bytes = bytes;
    out.source_pins = std::move(d.graph);
    out.emitted_pins = PinNetIsomorphismChecker::extract(out.schematic);
    require(PinNetIsomorphismChecker::equivalent(out.source_pins, out.emitted_pins), "read-back mismatch");
    out.fidelity_json = "{\"format\":\"" + out.format +
                        "\",\"isomorphic\":true,\"pin_count\":" + std::to_string(out.source_pins.size()) +
                        ",\"library_pin_count\":" + std::to_string(d.count) + ",\"losses\":[";
    for (std::size_t i = 0; i < d.losses.size(); ++i) {
        if (i) out.fidelity_json += ",";
        out.fidelity_json += "{\"construct\":\"" + d.losses[i] + "\",\"disposition\":\"source_attachment\"}";
    }
    out.fidelity_json += "]}\n";
    return out;
}
} // namespace kr
