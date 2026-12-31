// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/easyeda_project_converter.hpp"

#include "gerber_zip.hpp"
#include "kr/easyeda_pro_reader.hpp"
#include "kr/easyeda_reader.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Str = std::string;
using View = std::string_view;
using Files = std::map<Str, Str>;
using Json = detail::JsonValue;
using Rows = std::vector<Json>;
using Report = EasyEdaConversionReport;
using std::to_string;

void require(bool ok, const Str& what) {
    if (!ok) throw std::invalid_argument("EasyEDA: " + what);
}

Str lower(Str s) {
    for (auto& c : s)
        if ('A' <= c && c <= 'Z') c += 'a' - 'A';
    return s;
}

void offline(const Str& value) {
    auto s = lower(value);
    require(s.find("://") == Str::npos && !s.starts_with("//") && !s.starts_with("\\\\") &&
                !s.starts_with("file:") && !s.starts_with("http:") && !s.starts_with("https:"),
            "remote or external resource");
}

Json parse(View bytes) {
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    require(std::count_if(bytes.begin(), bytes.end(),
                          [](char c) { return c == ',' || c == '[' || c == '{'; }) <= 500000,
            "JSON token limit");
    Json v;
    Str error;
    if (!detail::StrictJsonParser(bytes).parse(v, error))
        throw std::invalid_argument("EasyEDA JSON: " + error);
    return v;
}

const Json& get(const Json& j, const Str& k) {
    static const Json empty;
    auto it = j.obj_val.find(k);
    return it == j.obj_val.end() ? empty : it->second;
}

Str text(const Json& v) {
    if (v.is_int) return to_string(v.int_val);
    return v.str_val;
}

Str field(const Json& r, size_t i) { return text(r.arr_val.at(i)); }

double number(const Str& s) {
    double result{};
    auto [end, ec] = kr::from_chars_double(s.data(), s.data() + s.size(), result);
    require(ec == std::errc{} && end == s.data() + s.size() && std::abs(result) <= 1e7, "invalid number");
    return result;
}

double num(const Json& r, size_t i) {
    auto& v = r.arr_val.at(i);
    require(v.kind == Json::Kind::Number && std::abs(v.num_val) <= 1e7, "invalid numeric record");
    return v.num_val;
}

Vec2 point(const Json& r, size_t i) { return {num(r, i), num(r, i + 1)}; }

std::vector<Str> split(View s, View sep) {
    std::vector<Str> result;
    for (;;) {
        size_t i = s.find(sep);
        require(result.size() < 100000, "too many fields");
        result.emplace_back(s.substr(0, i));
        if (i == View::npos) return result;
        s.remove_prefix(i + sep.size());
    }
}

Rows rows(const Str& s) {
    Rows result;
    for (auto& line : split(s, "\n")) {
        if (line.find_first_not_of(" \r\t") == Str::npos) continue;
        result.push_back(parse(line));
        require(!field(result.back(), 0).empty(), "invalid record");
    }
    require(!result.empty(), "empty document");
    return result;
}

Str json_string(View value) {
    Str s = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            constexpr char hex[] = "0123456789abcdef";
            s += "\\u00";
            s += hex[c >> 4];
            s += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') s += '\\';
            s += static_cast<char>(c);
        }
    }
    return s + "\"";
}

template <class T, class Format> Str array(const T& items, Format format) {
    Str s = "[";
    for (auto& item : items) {
        if (s.size() > 1) s += ",";
        s += format(item);
    }
    return s + "]";
}

Str safe(Str id) {
    for (auto& c : id)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
              c == '_'))
            c = '_';
    return id;
}

void valid_name(const Str& name) {
    require(!name.empty() && name.size() <= 64 && safe(name) == name, "invalid project name");
}

struct Part {
    Str value, package;
    std::vector<SchematicLibPin> pins;
};

// Keep source geometry independent of both the board and the regenerated
// sheet. Only endpoints, pins, labels and junctions join crossing wires.
using Point = std::pair<long long, long long>;
Point grid(Vec2 v) {
    require(std::abs(v.x) <= 1e6 && std::abs(v.y) <= 1e6, "schematic coordinate out of range");
    return {std::llround(v.x * 1000), std::llround(v.y * 1000)};
}
struct Sheet {
    Str title;
    std::map<Str, Part> parts;
    std::map<ExternalPin, Point> pins;
    std::vector<std::pair<Point, Point>> wires;
    std::vector<std::pair<Point, Str>> labels;
    std::set<Point> nc;
    std::map<Point, Point> parent;

    void pin(const Str& ref, Str n, Str name, Str type, Vec2 p) {
        require(!n.empty() && n.size() <= 128 && name.size() <= 512 && ref.size() <= 128 &&
                    pins.size() < 4096 && pins.emplace(ExternalPin{ref, n}, grid(p)).second,
                "missing, duplicate or excessive pins");
        static const Files types{{"0", "unspecified"},
                                 {"1", "input"},
                                 {"2", "output"},
                                 {"3", "bidirectional"},
                                 {"4", "passive"},
                                 {"in", "input"},
                                 {"out", "output"},
                                 {"io", "bidirectional"},
                                 {"pwr", "power_in"},
                                 {"input", "input"},
                                 {"output", "output"},
                                 {"passive", "passive"},
                                 {"bidirectional", "bidirectional"},
                                 {"power_in", "power_in"},
                                 {"power_out", "power_out"},
                                 {"nc", "no_connect"}};
        auto& part = parts.at(ref);
        auto& lib = part.pins.emplace_back();
        lib.number = n;
        lib.name = name.empty() ? n : name;
        auto it = types.find(lower(type));
        lib.electrical_type = it == types.end() ? "unspecified" : it->second;
        lib.at_x_mm = -5.08;
        lib.at_y_mm = -2.54 * static_cast<double>(part.pins.size() - 1);
    }
    void wire(const std::vector<Vec2>& pts) {
        require(pts.size() >= 2, "short wire");
        for (size_t i = 1; i < pts.size(); ++i) {
            auto a = grid(pts[i - 1]), b = grid(pts[i]);
            require(a != b && wires.size() < 8192, "invalid or excessive wires");
            parent[a] = a;
            parent[b] = b;
            wires.emplace_back(a, b);
        }
    }
    Point root(Point p) {
        while (parent.at(p) != p) {
            parent.at(p) = parent.at(parent.at(p));
            p = parent.at(p);
        }
        return p;
    }
    void resolve(Report& report, size_t index) {
        require(!parts.empty(), "empty sheet");
        for (auto& [key, p] : pins) parent[p] = p;
        for (auto& [p, name] : labels) parent[p] = p;
        require(parent.size() * wires.size() <= 16000000, "wire intersection budget");
        for (auto [a, b] : wires) {
            auto inside = [](auto x, auto y, auto v) { return std::min(x, y) <= v && v <= std::max(x, y); };
            for (auto& [p, unused] : parent) {
                if (inside(a.first, b.first, p.first) && inside(a.second, b.second, p.second) &&
                    (p.first - a.first) * (b.second - a.second) ==
                        (p.second - a.second) * (b.first - a.first))
                    parent.at(root(p)) = root(a);
            }
        }
        std::map<Point, Str> names;
        for (auto& [p, name] : labels) {
            require(!name.empty() && name.size() <= 512 && !name.starts_with("ImportedLocal_"),
                    "invalid net name");
            require(names.emplace(root(p), name).first->second == name, "conflicting net labels");
        }
        std::map<Point, size_t> counts;
        for (auto& [key, p] : pins) ++counts[root(p)];
        for (auto& [p, n] : names) require(counts.contains(p), "unbound label " + n);
        for (auto& [a, b] : wires) require(counts[root(a)] > 1 || names.contains(root(a)), "unbound wire");
        for (auto& [key, p] : pins) {
            auto r = root(p);
            if (counts.at(r) > 1 && !names.contains(r)) {
                names[r] = "ImportedLocal_" + to_string(index) + "_" + to_string(names.size());
                report.losses.push_back("Generated name for unlabelled net " + names.at(r));
            }
            require(!nc.erase(p) || (names[r].empty() && counts.at(r) == 1), "connected no-connect marker");
            require(report.source_pins.emplace(key, names[r]).second, "duplicate reference across sheets");
        }
        require(nc.empty(), "orphan no-connect marker");
    }
};

std::vector<Vec2> points(Str s) {
    std::replace(s.begin(), s.end(), ',', ' ');
    std::istringstream in(s);
    std::vector<Vec2> pts;
    Str x, y;
    while (in >> x) {
        require(bool(in >> y), "odd coordinate count");
        pts.push_back({number(x), number(y)});
    }
    return pts;
}

Str pin_field(const Str& s) {
    auto f = split(s, "~");
    return f.size() > 4 ? f[4] : f.back();
}

void standard_symbol(Sheet& sheet, const std::vector<Str>& items, Report& report) {
    auto header = split(items.front(), "~");
    auto attrs = split(header.at(3), "`");
    Files fields;
    for (size_t i = 1; i < attrs.size(); i += 2) fields[lower(attrs[i - 1])] = attrs[i];
    Str ref = fields["designator"];
    if (ref.empty()) ref = fields["name"];
    Str value = fields["value"];
    for (auto& item : items) {
        if (!item.starts_with("T~")) continue;
        auto f = split(item, "~");
        if (f.at(1) == "P") ref = f.at(12);
        if (f.at(1) == "N") value = f.at(12);
    }
    require(!ref.empty() && sheet.parts.emplace(ref, Part{value, fields["package"], {}}).second,
            "missing or duplicate designator");
    for (size_t i = 1; i < items.size(); ++i) {
        auto pin = split(items[i], "^^");
        auto f = split(pin.front(), "~");
        if (f[0] == "P") {
            auto n = pin.size() > 4 ? pin_field(pin[4]) : f.at(3);
            sheet.pin(ref, n.empty() ? f.at(3) : n, pin.size() > 3 ? pin_field(pin[3]) : "", f.at(2),
                      {number(f.at(4)), number(f.at(5))});
        } else if (f[0] != "T")
            report.losses.push_back(ref + " redrawn graphic " + f[0]);
    }
}

void standard_sheet(Sheet& sheet, const Json& j, Report& report) {
    for (auto& v : get(j, "shape").arr_val) {
        auto items = split(v.str_val, "#@$");
        auto f = split(items.front(), "~");
        auto pos = [&](size_t i) { return grid({number(f.at(i)), number(f.at(i + 1))}); };
        if (f[0] == "LIB")
            standard_symbol(sheet, items, report);
        else if (f[0] == "W")
            sheet.wire(points(f.at(1)));
        else if (f[0] == "J")
            sheet.parent[pos(1)] = pos(1);
        else if (f[0] == "O")
            sheet.nc.insert(pos(1));
        else if (f[0] == "N")
            sheet.labels.emplace_back(pos(1), f.at(4).starts_with("#") && f.size() > 5 ? f.at(5) : f.at(4));
        else if (f[0] == "F") {
            auto flag = split(items.front(), "^^");
            sheet.labels.emplace_back(pos(3), flag.size() > 2 ? split(flag[2], "~").front() : f.at(2));
        } else if (f[0] == "T" || f[0] == "R" || f[0] == "PL" || f[0] == "I")
            report.losses.push_back(sheet.title + " omitted graphic " + f[0]);
        else
            throw std::invalid_argument("Unsupported schematic record " + f[0]);
    }
}

using Attributes = std::map<Str, Files>;
Attributes properties(const Rows& doc) {
    Attributes attrs;
    for (const auto& r : doc)
        if (field(r, 0) == "ATTR" && r.arr_val.size() > 4) {
            auto value = field(r, 4);
            auto& map = attrs[field(r, 2)];
            require(map.emplace(field(r, 3), value).first->second == value, "conflicting attributes");
        }
    return attrs;
}

struct Symbol {
    Vec2 origin;
    std::vector<std::pair<Vec2, Files>> pins;
};

Symbol pro_symbol(const Rows& doc, Report& report, const Str& name) {
    Symbol sym;
    auto attrs = properties(doc);
    int units = 0;
    for (auto& r : doc) {
        auto tag = field(r, 0);
        if (tag == "HEAD") {
            auto& h = r.arr_val.at(1);
            sym.origin = {get(h, "originX").num_val, get(h, "originY").num_val};
        } else if (tag == "PIN")
            sym.pins.emplace_back(point(r, 4), attrs.at(field(r, 1)));
        else if (tag == "PART")
            require(++units <= 1, "multi-unit symbol " + name);
        else if (tag != "ATTR" && tag != "DOCTYPE")
            report.losses.push_back(name + " redrawn " + tag);
    }
    return sym;
}

void pro_sheet(Sheet& sheet, const Rows& doc, const Json& manifest, const std::map<Str, Symbol>& library,
               Report& report) {
    auto attrs = properties(doc);
    for (auto& r : doc) {
        auto tag = field(r, 0);
        if (tag == "COMPONENT" && r.arr_val.size() == 3) {
            require(sheet.parts.emplace(field(r, 1), Part{field(r, 2), {}, {}}).second,
                    "duplicate component");
        } else if (tag == "COMPONENT") {
            auto& a = attrs.at(field(r, 1));
            const Str devices = "devices";
            auto& device = get(get(manifest, devices), a["Device"]);
            for (auto& [k, v] : get(device, "attributes").obj_val) a.try_emplace(k, text(v));
            auto ref = a["Designator"], id = a["Symbol"];
            auto pos = point(r, 3);
            auto kind = text(get(get(get(manifest, "symbols"), id), "type"));
            if (kind == "18" || kind == "19" || !a["Global Net Name"].empty()) {
                sheet.labels.emplace_back(grid(pos),
                                          a["Global Net Name"].empty() ? a["Name"] : a["Global Net Name"]);
                continue;
            }
            require(!ref.empty() && library.contains(id) && kind != "20" && kind != "22",
                    "unresolved Pro symbol " + id);
            auto value = a["Value"].empty() ? a["Name"] : a["Value"];
            require(sheet.parts.emplace(ref, Part{value, a["Footprint"], {}}).second,
                    "duplicate component " + ref);
            auto& sym = library.at(id);
            auto& mirror = r.arr_val.at(6);
            Transform t{pos, num(r, 5), mirror.bool_val || mirror.num_val != 0};
            for (auto [p, attr] : sym.pins) {
                auto n = attr["Pin Number"].empty() ? attr["NUMBER"] : attr["Pin Number"];
                sheet.pin(ref, n, attr["Pin Name"], attr["Pin Type"], t.apply(p - sym.origin));
            }
        } else if (tag == "PIN")
            sheet.pin(field(r, 1), field(r, 2), field(r, 3), field(r, 4), point(r, 5));
        else if (tag == "WIRE") {
            auto add = [&](const Json& line, size_t start) {
                std::vector<Vec2> pts;
                for (size_t i = start; i < line.arr_val.size(); i += 2) pts.push_back(point(line, i));
                sheet.wire(pts);
                return pts.front();
            };
            if (r.arr_val.at(2).kind == Json::Kind::Array) {
                auto& a = attrs[field(r, 1)];
                auto name = a["NET"].empty() ? a["Net Name"] : a["NET"];
                require(!r.arr_val[2].arr_val.empty(), "empty wire");
                for (auto& line : r.arr_val[2].arr_val) {
                    auto start = add(line, 0);
                    if (!name.empty()) sheet.labels.emplace_back(grid(start), name);
                }
            } else
                add(r, 1);
        } else if (tag == "NETLABEL" || tag == "POWER")
            sheet.labels.emplace_back(grid(point(r, 2)), field(r, 1));
        else if (tag == "JUNCTION") {
            auto p = grid(point(r, 1));
            sheet.parent[p] = p;
        } else if (tag == "ATTR" && r.arr_val.size() == 4 && field(r, 2) == "Value")
            sheet.parts.at(field(r, 1)).value = field(r, 3);
        else if (tag == "TEXT" || tag == "RECT" || tag == "POLY" || tag == "FONTSTYLE" ||
                 tag == "LINESTYLE" || tag == "OBJ" || tag == "CIRCLE" || tag == "ARC" || tag == "BEZIER")
            report.losses.push_back(sheet.title + " omitted " + tag);
        else
            require(tag == "HEAD" || tag == "DOCTYPE" || tag == "ATTR",
                    "unsupported schematic record " + tag);
    }
}

struct Silk {
    Str layer, label;
    std::vector<Vec2> pts;
    double width, size, angle;
};

struct Design {
    EasyEdaBoard board;
    std::vector<Sheet> sheets;
    std::set<Str> board_only;
    std::vector<Silk> silk;
    std::map<Str, Str> footprints;
    Report report;

    Sheet& sheet(const Str& title) {
        require(sheets.size() < 128, "sheet count limit");
        auto& s = sheets.emplace_back();
        s.title = title;
        return s;
    }

    void standard(const Str& path, const Str& bytes) {
        auto doc = parse(bytes);
        auto type = text(get(get(doc, "head"), "docType"));
        auto title = text(get(get(get(doc, "head"), "c_para"), "name"));
        if (title.empty()) title = fs::path(path).stem().string();
        if (!get(doc, "schematics").arr_val.empty()) {
            for (auto& entry : get(doc, "schematics").arr_val) {
                auto& data = entry.obj_val.at("dataStr");
                auto& child = sheet(text(get(entry, "title")));
                if (child.title.empty()) child.title = title + "_" + to_string(sheets.size());
                standard_sheet(child, data.kind == Json::Kind::String ? parse(data.str_val) : data, report);
            }
            return;
        }
        if (type == "1") {
            standard_sheet(sheet(title), doc, report);
            return;
        }
        require(type == "3" && board.copper_layers.empty(), "expected one Standard PCB and schematic sheets");
        auto input = read_easyeda_input(bytes, path);
        std::set<Str> unresolved;
        for (const auto& part : input.records.unresolved_parts) unresolved.insert(part.designator);
        if (input.board.input)
            for (const auto& issue : input.board.input->issues) {
                if (issue.fact == InputFact::Geometry && issue.state == InputState::Absent &&
                    unresolved.contains(issue.object)) {
                    report.losses.push_back(issue.message);
                    continue;
                }
                require(issue.fact != InputFact::Outline && issue.fact != InputFact::Layers &&
                            issue.fact != InputFact::Spans &&
                            (issue.fact != InputFact::Geometry || issue.state == InputState::Unsupported),
                        issue.message);
            }
        board = std::move(input.records);
        require(board.doc_check.kind == EasyEdaDocumentKind::StandardPcb, "malformed PCB");
        for (const auto& part : board.unresolved_parts) {
            report.losses.push_back("Missing footprint geometry for " + part.designator + ". Supply the package before fabrication.");
        }
        std::erase_if(board.components, [](const auto& c) { return !c.resolved; });
        for (auto& diag : board.diagnostics) report.losses.push_back(diag);
        for (auto& u : board.unknown_shapes)
            report.losses.push_back("Unsupported " + u.command + " " + u.g_id);
        for (auto& item : get(doc, "shape").arr_val) {
            for (auto& primitive : split(item.str_val, "#@$")) {
                auto f = split(primitive, "~");
                if (f[0] != "TEXT" && f[0] != "TRACK") continue;
                bool label = f[0] == "TEXT";
                auto layer = f.at(label ? 7 : 2);
                if (layer != "3" && layer != "4") continue;
                Silk s;
                s.layer = layer == "3" ? "F.SilkS" : "B.SilkS";
                s.width = number(f.at(label ? 4 : 1)) * 254;
                s.angle = s.size = 0;
                if (label) {
                    if (f.at(1) == "P" || f.at(1) == "N") continue;
                    s.label = f.at(10);
                    s.size = number(f.at(9)) * 254;
                    s.angle = number(f.at(5));
                    s.pts.push_back({number(f.at(2)), number(f.at(3))});
                } else
                    s.pts = points(f.at(4));
                for (auto& p : s.pts) {
                    p = (p - board.origin_raw) * 254;
                    p.y = -p.y;
                }
                silk.push_back(std::move(s));
            }
        }
        if (board.non_copper_primitives)
            report.losses.push_back(
                "Review non-copper graphics. Only silk text, lines and component fields migrated.");
    }

    // Reuse the reader's surviving V3 records after revision resolution.
    // Map named fields to the V2 positions used by the footprint writer.
    static Json pro_row(const ProAuditEntry& entry) {
        if (entry.raw.starts_with('[')) return parse(entry.raw);
        View data(entry.raw);
        const auto delimiter = data.find("||");
        require(delimiter != View::npos, "invalid Pro record");
        data.remove_prefix(delimiter + 2);
        if (data.ends_with('|')) data.remove_suffix(1);
        const auto body = parse(data);
        Json row;
        row.kind = Json::Kind::Array;
        auto& fields = row.arr_val;
        fields.resize(16);
        fields[1].str_val = entry.id;
        const auto assign = [&](size_t i, const Str& key) { fields[i] = get(body, key); };
        if (entry.type == "LAYER") assign(2, "layerType");
        else if (entry.type == "COMPONENT") {
            assign(3, "layerId");
            assign(7, "attrs");
        } else if (entry.type == "PAD_NET") {
            assign(2, "padNum");
            assign(3, "padNet");
            assign(4, "padId");
        } else if (entry.type == "PAD") {
            assign(3, "netName");
            assign(4, "layerId");
            assign(5, "num");
            assign(6, "centerX");
            assign(7, "centerY");
            assign(8, "padAngle");
            assign(9, "hole");
            assign(10, "defaultPad");
            assign(15, "plated");
        } else throw std::invalid_argument("Unsupported Pro record " + entry.type);
        return row;
    }

    // Inspect the original footprint rows as well as the routed projection.
    // The latter does not retain the local pad axes or SLOT/OVAL variants.
    void pro_pads(const EasyEdaProBoard& native, const Json& manifest) {
        std::map<Str, Rows> definitions;
        Attributes attrs;
        Files roles, sides;
        std::map<ExternalPin, Str> pin_nets, id_nets;
        for (auto& e : native.audit) {
            if (e.type == "PAD") definitions[e.document].push_back(pro_row(e));
            if (e.document != native.pcb_id ||
                (e.type != "PAD_NET" && e.type != "LAYER" && e.type != "COMPONENT" && e.type != "ATTR"))
                continue;
            auto r = pro_row(e);
            if (e.type == "PAD_NET") {
                auto id = r.arr_val.size() > 4 ? field(r, 4) : Str{};
                auto& table = id.empty() ? pin_nets : id_nets;
                require(table.emplace(ExternalPin{e.id, id.empty() ? field(r, 2) : id}, field(r, 3))
                                .first->second == field(r, 3),
                        "conflicting pad nets");
            } else if (e.type == "LAYER" && e.fidelity == ProFidelity::Exact)
                roles[e.id] = field(r, 2);
            else if (e.type == "COMPONENT") {
                sides[e.id] = field(r, 3);
                if (r.arr_val.size() > 7)
                    for (auto& [k, v] : r.arr_val[7].obj_val) attrs[e.id].try_emplace(k, text(v));
            } else if (e.type == "ATTR") {
                auto key = r.arr_val.at(5).kind == Json::Kind::String ? 5 : 7;
                attrs[field(r, 3)][field(r, key)] = field(r, key + 1);
            }
        }
        auto place = [&](const Json& r, const ProComponent& c) {
            require(board.pads.size() < 100000, "pad count limit");
            auto& p = board.pads.emplace_back();
            p.g_id = field(r, 1);
            p.number = field(r, 5);
            p.component = c.designator;
            p.pos_um = c.placement.apply(point(r, 6) * 254);
            p.rotation_deg = c.placement.rot_deg + (c.placement.mirror_x ? -1 : 1) * num(r, 8);
            if (c.id.empty())
                p.net = field(r, 3);
            else if (id_nets.contains({c.id, p.g_id}))
                p.net = id_nets.at({c.id, p.g_id});
            else if (pin_nets.contains({c.id, p.number}))
                p.net = pin_nets.at({c.id, p.number});
            const auto& shape = r.arr_val.at(10);
            const auto& cut = r.arr_val.at(9);
            auto kind = field(shape, 0);
            require(kind == "ROUND" || kind == "OVAL" || kind == "ELLIPSE" || kind == "RECT",
                    "unsupported Pro pad " + kind);
            require(r.arr_val.size() <= 11 || r.arr_val[11].arr_val.empty(), "unsupported per-layer pad");
            p.shape = kind == "RECT" ? EasyEdaPadShape::Rect : EasyEdaPadShape::Oval;
            p.width_um = num(shape, 1) * 254;
            p.height_um = shape.arr_val.size() > 2 ? num(shape, 2) * 254 : p.width_um;
            require(p.width_um > 0 && p.height_um > 0, "nonpositive pad size");
            if (kind == "RECT" && shape.arr_val.size() > 3 && num(shape, 3) != 0)
                report.losses.push_back("Rounded corners squared on " + c.designator + "." + p.number);
            if (kind == "ELLIPSE" && p.width_um != p.height_um)
                report.losses.push_back("Ellipse approximated by oval on " + c.designator + "." + p.number);
            auto layer = field(r, 4);
            if (cut.kind == Json::Kind::Null) {
                auto role = roles[layer];
                require(role == "TOP" || role == "BOTTOM", "invalid surface pad layer");
                p.copper_layers.push_back((role == "TOP") != c.placement.mirror_x ? "F.Cu" : "B.Cu");
            } else {
                require((roles[layer] == "MULTI" || layer == "0") &&
                            (field(cut, 0) == "ROUND" || field(cut, 0) == "SLOT"),
                        "unsupported Pro drill or span");
                for (size_t i = 12; i <= 14 && i < r.arr_val.size(); ++i)
                    require(r.arr_val[i].num_val == 0, "offset or rotated drill");
                double w = num(cut, 1) * 254, h = cut.arr_val.size() > 2 ? num(cut, 2) * 254 : w;
                require(w > 0 && h > 0, "invalid drill");
                p.hole_radius_um = std::min(w, h) / 2;
                p.plated = r.arr_val.size() <= 15 || r.arr_val[15].bool_val || r.arr_val[15].num_val == 1;
                p.is_slot = w != h;
                auto axis = rotate({std::max(w - h, 0.0) / 2, std::max(h - w, 0.0) / 2}, p.rotation_deg);
                p.slot_start_um = p.pos_um - axis;
                p.slot_end_um = p.pos_um + axis;
            }
        };
        for (auto& c : native.components) {
            auto& a = attrs[c.id];
            auto package = c.footprint;
            if (package.empty())
                package =
                    text(get(get(get(get(manifest, "devices"), a["Device"]), "attributes"), "Footprint"));
            auto side = roles[sides[c.id]];
            require(!c.designator.empty() && (side == "TOP" || side == "BOTTOM") &&
                        package != native.pcb_id && definitions.contains(package),
                    "unresolved Pro footprint " + c.id);
            auto& part = board.components.emplace_back();
            part.designator = c.designator;
            part.package = package;
            part.value = a["Value"];
            part.layer = c.placement.mirror_x ? "B.Cu" : "F.Cu";
            part.pos_um = c.placement.offset;
            part.rotation_deg = c.placement.rot_deg;
            part.locked = c.locked;
            for (auto& r : definitions.at(package)) place(r, c);
        }
        for (auto& r : definitions[native.pcb_id]) place(r, {});
    }

    void pro_board(const Str& archive, const Json& manifest) {
        auto input = read_easyeda_pro_input(archive, "project.epro");
        auto& b = input.board;
        auto& native = std::get<EasyEdaProBoard>(input.records);
        auto net = [&](int n) { return n < 0 ? Str{} : b.nets.at(n).name; };
        for (auto& layer : b.layers) board.copper_layers.push_back(layer.name);
        board.outlines_um = b.boundaries;
        pro_pads(native, manifest);
        for (auto& w : b.fixed_wires) {
            auto layer = b.layers.at(w.layer).name;
            if (w.pts.size() == 2)
                board.tracks.push_back({net(w.net), {}, 0, layer, w.width, w.pts, w.locked});
            else {
                auto& arc = board.arcs.emplace_back();
                arc.net = net(w.net);
                arc.layer = layer;
                arc.width_um = w.width;
                arc.chord_pts_um = w.pts;
                arc.locked = w.locked;
            }
        }
        for (auto& pour : native.pours) {
            auto& z = board.pours.emplace_back();
            z.layer = b.layers.at(pour.layer).name;
            z.net = pour.net;
            z.g_id = pour.id;
            z.outline_um = pour.rings_um.at(0);
            z.cutouts_um.assign(pour.rings_um.begin() + 1, pour.rings_um.end());
        }
        for (auto& e : native.audit) {
            if (e.type == "PAD" || e.type == "COMPONENT") continue;
            if (native.generation == ProGeneration::LogV3) {
                if (e.fidelity != ProFidelity::Exact) report.losses.push_back(e.type + " " + e.id + " " + e.detail);
                continue;
            }
            if (e.document == native.pcb_id && e.type == "POLY" && e.fidelity == ProFidelity::Unsupported &&
                field(parse(e.raw), 4) == "11") {
                auto r = parse(e.raw);
                auto& path = r.arr_val.at(6);
                require(field(path, 0) == "R" && (path.arr_val.size() <= 6 || num(path, 6) == 0),
                        "unsupported outline");
                auto corner = point(path, 1) * 254;
                auto delta = point(path, 3) * 254;
                auto angle = path.arr_val.size() > 5 ? num(path, 5) : 0;
                board.outlines_um.push_back({corner, corner + rotate({delta.x, 0}, angle),
                                             corner + rotate(delta, angle),
                                             corner + rotate({0, delta.y}, angle)});
            } else if (e.document == native.pcb_id && e.type == "VIA") {
                auto r = parse(e.raw);
                auto& v = board.vias.emplace_back();
                v.net = field(r, 3);
                v.pos_um = point(r, 5) * 254;
                v.drill_um = num(r, 7) * 254;
                v.diameter_um = num(r, 8) * 254;
                require(v.diameter_um > v.drill_um && v.drill_um > 0, "invalid via");
            } else if (e.document == native.pcb_id &&
                       (e.type == "STRING" || (e.type == "LINE" && e.fidelity == ProFidelity::Unsupported))) {
                auto r = parse(e.raw);
                bool label = e.type == "STRING";
                auto layer = field(r, label ? 3 : 4);
                if (layer == "3" || layer == "4") {
                    Silk s{layer == "3" ? "F.SilkS" : "B.SilkS", {}, {}, num(r, 9) * 254, 0, 0};
                    if (label) {
                        s.label = field(r, 6);
                        s.size = num(r, 8) * 254;
                        s.pts = {point(r, 4) * 254};
                    } else
                        s.pts = {point(r, 5) * 254, point(r, 7) * 254};
                    silk.push_back(std::move(s));
                } else
                    report.losses.push_back("Unsupported layer " + layer + " " + e.id);
            } else if (e.fidelity != ProFidelity::Exact &&
                       (e.type != "POUR" || e.fidelity == ProFidelity::Unsupported) &&
                       e.fidelity != ProFidelity::Approximated)
                report.losses.push_back(e.type + " " + e.id + " " + e.detail);
        }
    }

    void pro(const Str& archive) {
        if (is_easyeda_pro_log(archive)) {
            pro_board(archive, {});
            return;
        }
        Files members;
        gerber_zip::read(archive, [&](Str path, Str data) {
            offline(path);
            require(members.emplace(path, std::move(data)).second, "duplicate ZIP entry");
        });
        Json manifest;
        if (members.contains("project.json")) manifest = parse(members.at("project.json"));
        std::map<Str, Symbol> symbols;
        Files names;
        for (auto& [id, group] : get(manifest, "schematics").obj_val)
            for (auto& v : get(group, "sheets").arr_val) {
                auto key = id + "/" + text(get(v, "id")), uuid = text(get(v, "uuid"));
                require(std::any_of(members.begin(), members.end(),
                                    [&](const auto& item) {
                                        auto& path = item.first;
                                        return path.ends_with("/" + key + ".esch") ||
                                               (!uuid.empty() && (path == uuid + ".esch" ||
                                                                  path.ends_with("/" + uuid + ".esch")));
                                    }),
                        "missing manifest sheet " + key);
                names[key] = text(get(v, "name"));
                names[uuid] = text(get(v, "name"));
            }
        for (auto& [path, data] : members) {
            auto key = fs::path(path).stem().string();
            if (path.ends_with(".esym"))
                require(symbols.emplace(key, pro_symbol(rows(data), report, key)).second, "duplicate symbol");
            else if (path.ends_with(".epcb") || path.ends_with(".efoo")) {
                (void)rows(data);
            } else if (!path.ends_with(".esch") && path != "project.json" && !path.starts_with("PCB/") &&
                       !path.starts_with("FOOTPRINT/") && !is_easyeda_pro_log(data))
                report.losses.push_back("Unused member " + path);
        }
        for (auto& [path, data] : members) {
            if (!path.ends_with(".esch")) continue;
            auto p = fs::path(path);
            auto key = p.stem().string();
            auto title = names[p.parent_path().filename().string() + "/" + key];
            if (title.empty()) title = names[key];
            pro_sheet(sheet(title.empty() ? key : title), rows(data), manifest, symbols, report);
        }
        pro_board(archive, manifest);
    }
};

using Links = std::map<Str, SchematicComponent>;

void stub(SchematicSheetSpec& sheet, double x, double y) {
    auto& wire = sheet.wires.emplace_back();
    wire.x1_mm = x;
    wire.x2_mm = x - 5.08;
    wire.y1_mm = wire.y2_mm = y;
}

void render_sheet(SchematicSheetSpec& output, const Sheet& source, Design& design,
                  SchematicProjectSpec& project, size_t index) {
    auto& report = design.report;
    auto& name = project.project_name;
    output.paper = "A0";
    output.title_block.title = source.title;
    auto child = &output != &project.root_sheet;
    size_t column = 0, row = 0;
    std::set<Str> nets;
    for (auto& [ref, part] : source.parts) {
        require(!part.pins.empty() && part.pins.size() <= 300 && ref == safe(ref),
                "invalid component " + ref);
        if (row + part.pins.size() > 300) {
            row = 0;
            ++column;
        }
        require(column < 11, "sheet layout limit");
        auto& symbol = output.lib_symbols.emplace_back();
        symbol.lib_id = name + ":" + ref;
        symbol.ref_prefix = ref.substr(0, ref.find_first_of("0123456789"));
        symbol.default_value = part.value.empty() ? ref : part.value;
        if (design.footprints.contains(ref))
            symbol.default_footprint = name + ":" + design.footprints.at(ref);
        symbol.pins = part.pins;
        symbol.rectangles.push_back({-2.54, 1.27, 12.7, symbol.pins.back().at_y_mm - 1.27});
        auto& instance = output.symbols.emplace_back();
        instance.lib_id = symbol.lib_id;
        instance.reference = ref;
        instance.value = symbol.default_value;
        instance.footprint = symbol.default_footprint;
        instance.x_mm = 60.96 + 101.6 * column;
        instance.y_mm = 25.4 + 2.54 * row;
        row += part.pins.size() + 5;
        report.preserved.emplace_back("symbol", ref + " " + instance.value + " " + instance.footprint);
        for (auto& p : part.pins) {
            if (p.electrical_type == "unspecified")
                report.losses.push_back("Verify electrical type for " + ref + "." + p.number);
            auto net = report.source_pins.at({ref, p.number});
            double x = instance.x_mm + p.at_x_mm, y = instance.y_mm - p.at_y_mm;
            if (net.empty()) {
                output.no_connects.push_back({x, y, {}});
                continue;
            }
            require(p.electrical_type != "no_connect", "connected NC pin");
            stub(output, x, y);
            if (child) {
                auto& label = output.hierarchical_labels.emplace_back();
                label.text = net;
                label.x_mm = x - 5.08;
                label.y_mm = y;
                nets.insert(net);
            } else {
                auto& label = output.global_labels.emplace_back();
                label.text = net;
                label.x_mm = x - 5.08;
                label.y_mm = y;
            }
        }
    }
    report.preserved.emplace_back("sheet", source.title + " " + output.file_name);
    if (!child) return;
    auto& root = project.root_sheet;
    auto& sub = root.sub_sheets.emplace_back();
    sub.sheetfile = output.file_name;
    sub.sheetname = source.title;
    sub.page = to_string(index + 2);
    sub.x_mm = 60.96 + 127 * (index % 9);
    sub.height_mm = std::max(20.32, 5.08 * (nets.size() + 2));
    sub.width_mm = 60.96;
    sub.y_mm = 25.4;
    for (size_t i = index % 9; i < index; i += 9) {
        auto& prev = root.sub_sheets.at(i);
        sub.y_mm = prev.y_mm + prev.height_mm + 15.24;
    }
    require(sub.y_mm + sub.height_mm < 810, "root sheet layout limit");
    for (auto& net : nets) {
        auto& pin = sub.pins.emplace_back();
        pin.name = net;
        pin.x_mm = sub.x_mm;
        pin.y_mm = sub.y_mm + 5.08 * sub.pins.size();
        stub(root, pin.x_mm, pin.y_mm);
        auto& label = root.global_labels.emplace_back();
        label.text = net;
        label.x_mm = pin.x_mm - 5.08;
        label.y_mm = pin.y_mm;
        report.preserved.emplace_back("sheet_pin", sub.sheetname + "/" + net);
    }
}

Links schematics(Design& design, const Str& name, Files& files) {
    auto& report = design.report;
    SchematicProjectSpec spec;
    spec.project_name = name;
    spec.root_sheet.file_name = name + ".kicad_sch";
    spec.root_sheet.paper = "A0";
    std::set<Str> titles, refs;
    for (size_t i = 0; i < design.sheets.size(); ++i) {
        auto& sheet = design.sheets[i];
        for (auto& [ref, part] : sheet.parts)
            require(refs.insert(lower(ref)).second, "duplicate reference " + ref);
        sheet.resolve(report, i);
        while (!titles.insert(sheet.title).second) sheet.title += "_" + to_string(i + 1);
        auto& out = design.sheets.size() == 1 ? spec.root_sheet : spec.child_sheets.emplace_back();
        if (&out != &spec.root_sheet) out.file_name = name + "_" + to_string(i + 1) + ".kicad_sch";
        render_sheet(out, sheet, design, spec, i);
    }
    report.losses.push_back("Symbols and wire geometry redrawn on grid. Isolated pins marked no-connect.");
    Str library = "(kicad_symbol_lib (version 20251024) (generator hyperroute)\n";
    for (auto& file : generate_schematic_project(spec)) {
        auto root = parse_kicad_sexpr(file.content);
        for (auto sym : root.find("lib_symbols")->find_all("symbol")) {
            auto& id = sym->items.at(1);
            library += "(symbol " + quote_kicad_string(id.atom.substr(name.size() + 1)) +
                       file.content.substr(id.byte_end, sym->byte_end - id.byte_end) + "\n";
        }
        files.emplace(file.relative_path, std::move(file.content));
    }
    auto netlist = extract_schematic_netlist_memory(spec.root_sheet.file_name, files);
    Links links;
    for (auto& comp : netlist.components) {
        require(links.emplace(comp.reference, comp).second, "duplicate emitted reference");
        for (auto& p : comp.pins)
            require(report.emitted_pins.emplace(ExternalPin{comp.reference, p.number}, p.net_name).second,
                    "duplicate emitted pin");
    }
    report.isomorphic = PinNetIsomorphismChecker::equivalent(report.source_pins, report.emitted_pins);
    require(report.isomorphic && !report.source_pins.empty(), "pin-net read-back mismatch");
    files[name + ".kicad_sym"] = library + ")\n";
    return links;
}

Str fmt(double n) {
    require(std::isfinite(n), "invalid dimension");
    char buffer[64];
    auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), n, std::chars_format::fixed, 6);
    require(ec == std::errc{}, "dimension out of range");
    while (end[-1] == '0') --end;
    if (end[-1] == '.') --end;
    Str s(buffer, end);
    return s == "-0" ? "0" : s;
}

Str mm(double um) { return fmt(um / 1000); }
Str xy(Vec2 p) { return mm(p.x) + " " + mm(-p.y); }
Str q(View s) { return quote_kicad_string(s); }
Str net_field(const Str& n) { return n.empty() ? "" : " (net " + q(n) + ")"; }
Str locked(bool value) { return value ? " (locked yes)" : ""; }

Str pad_text(const EasyEdaPad& p, const EasyEdaComponent& c, bool placed) {
    Vec2 local = rotate(p.pos_um - c.pos_um, -c.rotation_deg);
    bool flip = !placed && c.layer == "B.Cu";
    if (flip) local.y = -local.y;
    const double angle = placed ? p.rotation_deg : (p.rotation_deg - c.rotation_deg) * (flip ? -1 : 1);
    bool drilled = p.hole_radius_um > 0;
    Str kind = drilled ? (p.plated ? "thru_hole" : "np_thru_hole") : "smd";
    Str shape = p.shape == EasyEdaPadShape::Rect ? "rect" : p.width_um == p.height_um ? "circle" : "oval";
    require(p.shape != EasyEdaPadShape::Polygon, "unsupported polygon pad " + p.g_id);
    Str s = " (pad " + q(p.number) + " " + kind + " " + shape + " (at " + xy(local) + " " + fmt(angle) +
            ") (size " + mm(p.width_um) + " " + mm(p.height_um) + ")";
    if (drilled) {
        double w = 2 * p.hole_radius_um;
        Str drill = mm(w);
        if (p.is_slot) {
            auto delta = rotate(p.slot_end_um - p.slot_start_um, -p.rotation_deg);
            require(std::min(std::abs(delta.x), std::abs(delta.y)) < 0.001 &&
                        norm((p.slot_end_um + p.slot_start_um) * 0.5 - p.pos_um) < 0.001,
                    "off-axis slot " + p.g_id);
            drill = "oval " + mm(w + std::abs(delta.x)) + " " + mm(w + std::abs(delta.y));
        }
        s += " (drill " + drill + ") (layers \"*.Cu\" \"*.Mask\")";
    } else {
        require(p.copper_layers.size() == 1, "unresolved pad layer");
        Str side = p.copper_layers.front().substr(0, 1);
        require(side == "F" || side == "B", "internal SMD pad");
        if (flip) side = side == "F" ? "B" : "F";
        s += " (layers " + q(side + ".Cu") + " " + q(side + ".Paste") + " " + q(side + ".Mask") + ")";
    }
    if (placed) s += net_field(p.net) + locked(p.locked);
    return s + ")\n";
}

Str footprint(const EasyEdaComponent& c, const Str& id, const std::vector<const EasyEdaPad*>& pads,
              const SchematicComponent* link, bool placed, bool mechanical) {
    Str s = "(footprint " + q(id);
    if (!placed) s += " (version 20260206) (generator hyperroute)";
    bool back = placed && c.layer == "B.Cu";
    s += " (layer " + q(back ? "B.Cu" : "F.Cu") + ")";
    if (placed) {
        s += " (uuid " + q(deterministic_schematic_uuid("footprint", id)) + ") (at " + xy(c.pos_um) + " " +
             fmt(c.rotation_deg) + ")" + locked(c.locked);
        if (link)
            s += " (path " + q(link->path) + ") (sheetname " + q(link->sheetname) + ") (sheetfile " +
                 q(link->sheetfile) + ")";
    }
    if (mechanical) s += " (attr board_only exclude_from_pos_files exclude_from_bom)";
    auto prop = [&](Str key, Str value, Str y, Str layer) {
        s += "\n (property " + q(key) + " " + q(value) + " (at 0 " + y + " 0) (layer " +
             q((back ? "B." : "F.") + layer) + ")" + (mechanical ? " (hide yes)" : "") +
             " (effects (font (size 1 1) (thickness 0.15))" + (back ? " (justify mirror)" : "") + "))";
    };
    prop("Reference", placed ? c.designator : "REF**", "-2", "SilkS");
    if (!mechanical) prop("Value", link ? link->value : c.value, "2", "Fab");
    s += "\n";
    for (auto p : pads) s += pad_text(*p, c, placed);
    return s + ")\n";
}

Str line(Vec2 a, Vec2 b, double width, const Str& layer) {
    return "(gr_line (start " + xy(a) + ") (end " + xy(b) + ") (stroke (width " + mm(width) +
           ") (type solid)) (layer " + q(layer) + "))\n";
}

Str polygon(const std::vector<Vec2>& ring) {
    require(ring.size() >= 3, "invalid polygon");
    Str s = " (polygon (pts";
    for (auto p : ring) s += " (xy " + xy(p) + ")";
    return s + "))";
}

void cross_check(const KiCadPcb& pcb, const Links& links, Report& report, const std::set<Str>& mechanical) {
    std::set<Str> refs;
    for (auto& fp : pcb.footprints) {
        if (mechanical.contains(fp.reference)) continue;
        refs.insert(fp.reference);
        if (!links.contains(fp.reference))
            report.mismatches.push_back("PCB only footprint " + fp.reference);
        else if (links.at(fp.reference).footprint != fp.library_id ||
                 links.at(fp.reference).value != fp.value)
            report.mismatches.push_back("Component fields differ " + fp.reference);
        for (auto& p : fp.pads) {
            if (p.pad_number.empty() && p.net_name.empty()) continue;
            ExternalPin key{fp.reference, p.pad_number};
            if (report.pcb_pads.emplace(key, p.net_name).first->second != p.net_name)
                report.mismatches.push_back("Conflicting pad nets " + fp.reference + "." + p.pad_number);
            if (!report.source_pins.contains(key))
                report.mismatches.push_back("Extra pad " + fp.reference + "." + p.pad_number);
        }
    }
    for (auto& [ref, c] : links)
        if (!refs.contains(ref)) report.mismatches.push_back("Missing footprint " + ref);
    for (auto& [key, n] : report.source_pins) {
        auto id = key.first + "." + key.second;
        auto it = report.pcb_pads.find(key);
        if (it == report.pcb_pads.end())
            report.mismatches.push_back("Missing pad " + id);
        else if (it->second != n || report.emitted_pins.at(key) != n)
            report.mismatches.push_back("Net mismatch " + id + " schematic " + n + " PCB " + it->second);
    }
}

void write_board(Design& design, const Links& links, const Str& name, Files& files) {
    auto& b = design.board;
    auto& report = design.report;
    auto& layers = b.copper_layers;
    require(!b.outlines_um.empty(), "missing closed outline");
    require(layers.size() >= 2 && layers.size() <= 32 && layers.size() % 2 == 0 && layers.front() == "F.Cu" &&
                layers.back() == "B.Cu",
            "invalid copper stack");
    Str pcb = "(kicad_pcb (version 20260206) (generator hyperroute)\n (general (thickness 1.6))\n (layers";
    Str stack = " (setup (stackup";
    for (size_t i = 0; i < layers.size(); ++i) {
        auto& layer = layers[i];
        auto id = i == 0 ? 0 : i + 1 == layers.size() ? 2 : 2 * i + 2;
        if (id > 2) require(layer == "In" + to_string(i) + ".Cu", "nonconsecutive inner layers");
        pcb += " (" + to_string(id) + " " + q(layer) + " signal)";
        if (i)
            stack += " (layer " + q("dielectric " + to_string(i)) + " (type \"core\") (thickness " +
                     fmt((1.6 - 0.035 * layers.size()) / (layers.size() - 1)) + "))";
        stack += " (layer " + q(layer) + " (type \"copper\") (thickness 0.035))";
        report.preserved.emplace_back("layer", layer);
    }
    pcb += R"( (1 "F.Mask" user) (3 "B.Mask" user) (5 "F.SilkS" user) (7 "B.SilkS" user)
 (13 "F.Paste" user) (15 "B.Paste" user) (25 "Edge.Cuts" user) (35 "F.Fab" user) (33 "B.Fab" user))
)" + stack +
           "))\n";
    report.losses.push_back("Defaulted dielectric, 1.6 mm stack, 35 um copper and layer types.");
    auto outline = [&](const std::vector<Vec2>& ring) {
        require(ring.size() >= 3, "open outline");
        for (size_t i = 0; i < ring.size(); ++i) {
            auto a = ring[i], z = ring[(i + 1) % ring.size()];
            if (norm(a - z) > 0.0005) pcb += line(a, z, 50, "Edge.Cuts");
        }
        report.preserved.emplace_back("Edge.Cuts", xy(ring.front()));
    };
    for (auto& ring : b.outlines_um) outline(ring);
    for (auto& ring : b.board_cutouts_um) outline(ring);
    std::map<Str, std::vector<const EasyEdaPad*>> pads;
    for (auto& h : b.holes) {
        auto& p = b.pads.emplace_back();
        p.component = h.component;
        p.g_id = h.g_id;
        p.pos_um = h.pos_um;
        p.width_um = p.height_um = 2 * h.radius_um;
        p.hole_radius_um = h.radius_um;
        p.plated = false;
        p.shape = EasyEdaPadShape::Ellipse;
    }
    for (auto& p : b.pads) {
        if (p.shape == EasyEdaPadShape::Ellipse && p.width_um != p.height_um)
            report.losses.push_back("Ellipse approximated by oval on " + p.component + "." + p.number);
        if (p.component.empty()) {
            auto& part = b.components.emplace_back();
            part.designator = "Mechanical_" + to_string(b.components.size());
            part.layer = "F.Cu";
            part.pos_um = p.pos_um;
            p.component = part.designator;
            if (p.number.empty() && !p.plated && p.net.empty()) design.board_only.insert(p.component);
            require(design.footprints.emplace(p.component, p.component).second,
                    "mechanical reference collision");
        }
        pads[p.component].push_back(&p);
        report.preserved.emplace_back(p.is_slot  ? "slot"
                                      : p.plated ? "pad"
                                                 : "hole",
                                      p.component + "." + p.number + " " + p.net);
    }
    for (auto& c : b.components) {
        auto& ref = c.designator;
        auto& id = design.footprints.at(ref);
        auto link = links.contains(ref) ? &links.at(ref) : nullptr;
        if (link && !c.value.empty() && c.value != link->value)
            report.mismatches.push_back("Value " + ref + " PCB " + c.value + " schematic " + link->value);
        require(pads.contains(ref), "no local pads for " + ref);
        pcb += footprint(c, name + ":" + id, pads.at(ref), link, true, design.board_only.contains(ref));
        auto module_path = name + ".pretty/" + id + ".kicad_mod";
        require(!files.contains(module_path), "duplicate module " + id);
        files[module_path] = footprint(c, id, pads.at(ref), link, false, design.board_only.contains(ref));
        report.preserved.emplace_back("footprint", ref + " " + c.package + " " + id);
        pads.erase(ref);
    }
    require(pads.empty(), "orphan pad");
    for (auto& t : b.tracks)
        for (size_t i = 1; i < t.pts_um.size(); ++i) {
            auto pos = xy(t.pts_um[i - 1]);
            pcb += " (segment (start " + pos + ") (end " + xy(t.pts_um[i]) + ") (width " + mm(t.width_um) +
                   ") (layer " + q(t.layer) + ")" + net_field(t.net) + locked(t.locked) + ")\n";
            report.preserved.emplace_back("track", t.net + " " + t.layer + " " + pos);
        }
    for (auto& a : b.arcs) {
        auto& pts = a.chord_pts_um;
        require(pts.size() >= 3, "short arc");
        pcb += " (arc (start " + xy(pts.front()) + ") (mid " + xy(pts[pts.size() / 2]) + ") (end " +
               xy(pts.back()) + ") (width " + mm(a.width_um) + ") (layer " + q(a.layer) + ")" +
               net_field(a.net) + locked(a.locked) + ")\n";
        report.preserved.emplace_back("arc", a.net + " " + xy(pts.front()));
    }
    for (auto& v : b.vias) {
        pcb += " (via (at " + xy(v.pos_um) + ") (size " + mm(v.diameter_um) + ") (drill " + mm(v.drill_um) +
               ") (layers \"F.Cu\" \"B.Cu\")" + net_field(v.net) + locked(v.locked) + ")\n";
        report.preserved.emplace_back("via", v.net + " " + xy(v.pos_um));
    }
    for (auto& r : b.regions) {
        if (r.kind == EasyEdaRegionKind::CopperSolid) {
            auto& z = b.pours.emplace_back();
            z.outline_um = r.outline_um;
            z.layer = r.layer;
            z.net = r.net;
            report.losses.push_back("Solid region imported as refillable zone " + r.g_id);
        } else if (r.kind == EasyEdaRegionKind::Keepout) {
            auto scope = r.layer_id == 11 ? Str(" (layers \"*.Cu\")") : " (layer " + q(r.layer) + ")";
            pcb +=
                " (zone (net \"\")" + scope +
                " (hatch edge 0.5) (keepout (tracks not_allowed)"
                " (vias not_allowed) (pads not_allowed) (copperpour not_allowed) (footprints not_allowed))" +
                polygon(r.outline_um) + ")\n";
            report.preserved.emplace_back("keepout", r.g_id);
            report.losses.push_back("Check conservative all-object keepout " + r.g_id);
        } else if (r.kind == EasyEdaRegionKind::PlaneCutout)
            report.losses.push_back("Review cutout against overlapping pours " + r.g_id);
    }
    for (auto& z : b.pours) {
        pcb += " (zone (net " + q(z.net) + ") (layer " + q(z.layer) +
               ") (hatch edge 0.5) (connect_pads (clearance " +
               mm(z.clearance_um > 0 ? z.clearance_um : 200) +
               ")) (min_thickness 0.1) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))" +
               polygon(z.outline_um);
        for (auto& cut : z.cutouts_um) pcb += polygon(cut);
        pcb += ")\n";
        report.preserved.emplace_back("zone", z.net + " " + z.layer + " " + z.g_id);
        report.losses.push_back("Refill and review thermals, clearance and priority for " + z.net + " on " +
                                z.layer);
    }
    for (auto& s : design.silk) {
        if (!s.label.empty())
            pcb += " (gr_text " + q(s.label) + " (at " + xy(s.pts.at(0)) + " " + fmt(s.angle) + ") (layer " +
                   q(s.layer) + ") (effects (font (size " + mm(s.size) + " " + mm(s.size) + ") (thickness " +
                   mm(s.width) + "))" + (s.layer == "B.SilkS" ? " (justify mirror)" : "") + "))\n";
        else
            for (size_t i = 1; i < s.pts.size(); ++i) pcb += line(s.pts[i - 1], s.pts[i], s.width, s.layer);
        report.preserved.emplace_back("silkscreen", s.layer + " " + s.label + " " + xy(s.pts.at(0)));
    }
    pcb += ")\n";
    auto parsed = read_kicad_pcb(pcb);
    std::set<Str> schematic_nets;
    for (auto& [pin, net] : report.source_pins) schematic_nets.insert(net);
    for (auto& n : parsed.nets) {
        report.preserved.emplace_back("net", n.name);
        if (!n.name.empty() && !schematic_nets.contains(n.name))
            report.mismatches.push_back("PCB only net " + n.name);
    }
    cross_check(parsed, links, report, design.board_only);
    files[name + ".kicad_pcb"] = std::move(pcb);
}

void project_files(const Str& name, const EasyEdaRuleSet& rules, Files& files, Report& report) {
    auto rule = [&](Str key, std::optional<double> value, double fallback) {
        if (!value)
            report.losses.push_back("Defaulted " + key + " to " + mm(fallback) + " mm");
        else
            report.preserved.emplace_back("rule", key + " " + mm(*value) + " mm");
        return "," + json_string(key) + ":" + mm(value.value_or(fallback));
    };
    Str settings = "{\"name\":\"Default\"";
    settings += rule("clearance", rules.clearance_um, 200);
    settings += rule("track_width", rules.track_width_um, 250);
    settings += rule("via_diameter", rules.via_diameter_um, 600);
    settings += rule("via_drill", rules.via_drill_um, 300);
    report.losses.push_back("Defaulted netclass assignments and remaining design rules.");
    for (auto& k : rules.unsupported_rules) report.losses.push_back("Unsupported rule " + k);
    files[name + ".kicad_pro"] = "{\"meta\":{\"filename\":" + json_string(name + ".kicad_pro") +
                                 ",\"version\":1},\"net_settings\":{\"classes\":[" + settings +
                                 "}],\"meta\":{\"version\":4}}}\n";
    for (Str lib : {"sym", "fp"}) {
        if (lib == "sym" && !files.contains(name + ".kicad_sym")) continue;
        auto ext = lib == "sym" ? ".kicad_sym" : ".pretty";
        files[lib + "-lib-table"] = "(" + lib + "_lib_table (version 7)\n (lib (name " + q(name) +
                                    ") (type \"KiCad\") (uri " + q("${KIPRJMOD}/" + name + ext) +
                                    ") (options \"\") (descr \"\")))\n";
    }
}

} // namespace

std::string EasyEdaConversionReport::json() const {
    auto graph = [](const PinNetGraph& pins) {
        return array(pins, [](auto& p) {
            return "{\"reference\":" + json_string(p.first.first) +
                   ",\"pin\":" + json_string(p.first.second) + ",\"net\":" + json_string(p.second) + "}";
        });
    };
    return "{\"format\":" + json_string(format) + ",\"isomorphic\":" + (isomorphic ? "true" : "false") +
           ",\"source_pins\":" + graph(source_pins) + ",\"emitted_pins\":" + graph(emitted_pins) +
           ",\"pcb_pads\":" + graph(pcb_pads) + ",\"preserved\":" +
           array(preserved,
                 [](auto& p) {
                     return "{\"kind\":" + json_string(p.first) + ",\"id\":" + json_string(p.second) + "}";
                 }) +
           ",\"losses\":" + array(losses, json_string) + ",\"mismatches\":" + array(mismatches, json_string) +
           ",\"cleanup\":" + array(cleanup, json_string) + "}\n";
}

EasyEdaProject convert_easyeda_project(const Files& inputs, const Str& name) {
    valid_name(name);
    require(!inputs.empty() && inputs.size() <= gerber_zip::max_files, "input count limit");
    Design d;
    size_t remaining = gerber_zip::max_total;
    auto& r = d.report;
    for (auto& [path, bytes] : inputs) {
        offline(path);
        const auto ext = lower(fs::path(path).extension().string());
        const bool pro = ext == ".epro" || ext == ".epro2" || ext == ".eprj3" ||
                         ext == ".eprj2" || bytes.starts_with("PK\x03\x04") || is_easyeda_pro_log(bytes);
        require(bytes.size() <= remaining &&
                    bytes.size() <= (pro ? gerber_zip::max_archive : gerber_zip::max_file),
                "input size limit");
        remaining -= bytes.size();
        if (pro) {
            require(inputs.size() == 1, "mixed archive and JSON inputs");
            r.format = "EasyEDA Pro";
            d.pro(bytes);
        } else {
            r.format = "EasyEDA Standard";
            d.standard(path, bytes);
        }
    }
    require(!d.board.components.empty(), "expected a populated PCB");
    std::map<Str, Str> packages;
    std::set<Str> module_names;
    for (auto& c : d.board.components) {
        require(!c.designator.empty() && safe(c.designator) == c.designator &&
                    packages.emplace(c.designator, c.package).second,
                "invalid PCB reference");
        Str id = safe(c.package).substr(0, 80) + "_" + c.designator;
        require(id.size() <= 180 && module_names.insert(lower(id)).second,
                "invalid or duplicate footprint name");
        d.footprints.emplace(c.designator, id);
    }
    for (auto& sheet : d.sheets)
        for (auto& [ref, p] : sheet.parts)
            if (!p.package.empty() && packages.contains(ref) && p.package != packages.at(ref))
                r.mismatches.push_back("Package " + ref + " schematic " + p.package + " PCB " +
                                       packages.at(ref));
    Files files;
    Links links;
    if (d.sheets.empty()) {
        r.losses.push_back("PCB only. No schematic was supplied for pin-net verification.");
    } else links = schematics(d, name, files);
    write_board(d, links, name, files);
    project_files(name, d.board.rules, files, r);
    r.losses.push_back("Review silk placement and fonts, missing artwork, component fields and lock states.");
    r.cleanup = {"Review every loss and reconcile schematic pins with PCB pads.",
                 "Confirm the layer stack, netclasses, clearances, drills and board outline.",
                 "Check footprint orientation and polarity. Refill all zones.",
                 "Resolve ERC, DRC and unconnected items before ordering."};
    for (auto& [path, data] : files) r.preserved.emplace_back("file", path + " " + input_sha256(data));
    files["conversion_report.json"] = r.json();
    return {std::move(files), std::move(r)};
}

EasyEdaConversionReport convert_easyeda_project_files(const std::vector<fs::path>& inputs,
                                                      const fs::path& output, const Str& name) {
    offline(output.string());
    Files files;
    size_t remaining = gerber_zip::max_total;
    auto add = [&](const fs::path& p) {
        require(files.size() < gerber_zip::max_files && fs::is_regular_file(fs::symlink_status(p)),
                "invalid input file");
        auto size = fs::file_size(p);
        require(size <= remaining, "project too large");
        remaining -= size;
        Str data(size, '\0');
        std::ifstream in(p, std::ios::binary);
        require(bool(in.read(data.data(), static_cast<std::streamsize>(size))) && in.peek() == EOF,
                "input read failed");
        require(files.emplace(p.filename().string(), std::move(data)).second, "duplicate input name");
    };
    for (auto& path : inputs) {
        offline(path.string());
        if (fs::is_directory(fs::symlink_status(path))) {
            for (auto& entry : fs::directory_iterator(path))
                if (lower(entry.path().extension().string()) == ".json") add(entry.path());
        } else
            add(path);
    }
    auto project = convert_easyeda_project(files, name);
    require(fs::create_directories(output), "output must be a new directory");
    try {
        for (auto& [file, bytes] : project.files) {
            auto dest = output / file;
            fs::create_directories(dest.parent_path());
            std::ofstream stream(dest, std::ios::binary);
            stream << bytes;
            stream.close();
            require(bool(stream), "output write failed");
        }
    } catch (...) {
        fs::remove_all(output);
        throw;
    }
    return project.report;
}
} // namespace kr

#ifdef KR_EASYEDA_PROJECT_MAIN
#include <iostream>
int main(int argc, char** argv) {
    try {
        constexpr auto usage = "Usage: kr_easyeda_to_kicad OUTPUT NAME INPUT...\n"
            "Use a new output directory and a project name. Supply Standard JSON files or one Pro "
            "ZIP (.epro, .epro2) or DOCHEAD log (.eprj2, .eprj3).\n"
            "Example: kr_easyeda_to_kicad converted demo board.json\n";
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << usage;
            return 0;
        }
        if (argc < 4) throw std::invalid_argument(usage);
        const auto report = kr::convert_easyeda_project_files({argv + 3, argv + argc}, argv[1], argv[2]);
        for (const auto& loss : report.losses) std::cerr << "Review: " << loss << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#endif
