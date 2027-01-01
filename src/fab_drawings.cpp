// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_drawings.hpp"

#include "aperture_check.hpp"
#include "board_shapes.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/board_audit.hpp"
#include "kr/board_input.hpp"
#include "kr/gui_schematic.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using Strings = std::vector<std::string>;
using Records = std::map<std::string, std::string>;
using Point = schematic::Point;
using detail::plot_json_string;

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

std::string number(double x) {
    char buf[64];
    const auto result = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::fixed, 6);
    require(std::isfinite(x) && result.ec == std::errc{}, "Invalid drawing number");
    auto* end = result.ptr;
    while (end[-1] == '0') --end;
    if (end[-1] == '.') --end;
    std::string s(buf, end);
    return s == "-0" ? "0" : s;
}

std::string mm(double um) { return number(um / 1000); }

const Json& field(const Json& j, const std::string& key, Kind kind) {
    const auto i = j.obj_val.find(key);
    require(i != j.obj_val.end() && i->second.kind == kind, "Missing or invalid " + key);
    return i->second;
}

std::string value(const Json& j, const std::string& key) {
    return field(j, key, Kind::String).str_val;
}

void keys(const Json& j, const std::set<std::string>& allowed) {
    require(j.kind == Kind::Object, "Expected a JSON object");
    for (const auto& [key, unused] : j.obj_val) require(allowed.contains(key), "Unknown field " + key);
}

Json parse(std::string_view bytes) {
    Json j;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(j, error)) throw std::invalid_argument(error);
    require(field(j, "schema_version", Kind::Number).int_val == 1, "Expected drawing schema version 1");
    return j;
}

Strings strings(const Json& j, const std::string& key) {
    Strings result;
    for (const auto& v : field(j, key, Kind::Array).arr_val) {
        require(v.kind == Kind::String && !v.str_val.empty(), "Expected text in " + key);
        result.push_back(v.str_val);
    }
    return result;
}

std::string json(const Strings& list) {
    std::string s = "[";
    for (const auto& v : list) {
        if (s.size() > 1) s += ',';
        s += plot_json_string(v);
    }
    return s + "]";
}

std::string json(const Records& rows) {
    std::string s = "{";
    for (const auto& [id, data] : rows) {
        if (s.size() > 1) s += ',';
        s += plot_json_string(id) + ":" + plot_json_string(data);
    }
    return s + "}";
}

// Keep the source bytes except for the order of pads within each footprint
// and vias on the board. The sidecar also records the unmodified file hash.
std::string ordered_input(const KiCadPcb& pcb, const KiCadSExpr& owner) {
    const bool root = owner.head() == "kicad_pcb";
    const auto nodes = owner.find_all(root ? "via" : "pad");
    std::vector<std::string_view> parts;
    const std::string_view raw(pcb.raw_text);
    for (const auto* n : nodes) parts.push_back(raw.substr(n->byte_start, n->byte_end - n->byte_start));
    std::sort(parts.begin(), parts.end());
    auto pos = root ? 0 : owner.byte_start;
    std::string result;
    auto part = parts.begin();
    for (const auto& n : owner.items) {
        if (n.head() == (root ? "via" : "pad")) {
            result += raw.substr(pos, n.byte_start - pos);
            result += *part++;
        } else if (root && n.head() == "footprint") {
            result += raw.substr(pos, n.byte_start - pos);
            result += ordered_input(pcb, n);
        } else continue;
        pos = n.byte_end;
    }
    result += raw.substr(pos, (root ? raw.size() : owner.byte_end) - pos);
    return result;
}

struct Template {
    double width, height;
    std::string title, variant;
    Strings views, tables, notes, revisions;
    Records tolerances;
    std::map<std::string, double> targets;
    std::vector<Json> dimensions, callouts;

    explicit Template(const Json& j) {
        keys(j, {"schema_version", "sheet_mm", "title", "variant", "viewports", "tables", "notes",
                 "revisions", "tolerance_mm", "impedance_ohm", "dimensions", "callouts"});
        const auto& size = field(j, "sheet_mm", Kind::Array).arr_val;
        require(size.size() == 2 && size[0].num_val >= 297 && size[0].num_val <= 1189 &&
                size[1].num_val >= 210 && size[1].num_val <= 841, "Invalid sheet size");
        width = size[0].num_val;
        height = size[1].num_val;
        title = value(j, "title");
        variant = value(j, "variant");
        views = strings(j, "viewports");
        tables = strings(j, "tables");
        notes = strings(j, "notes");
        revisions = strings(j, "revisions");
        require(!title.empty() && std::multiset<std::string>(views.begin(), views.end()) ==
                    std::multiset<std::string>{"outline", "drill", "top", "bottom"} &&
                std::multiset<std::string>(tables.begin(), tables.end()) ==
                    std::multiset<std::string>{"drills", "stackup", "impedance", "bom"},
                "Supply the title and each viewport and table once");
        const auto tol = field(j, "tolerance_mm", Kind::Object);
        keys(tol, {"PTH", "NPTH"});
        for (const auto& [name, v] : tol.obj_val) {
            require(v.kind == Kind::Number && v.num_val >= 0, "Invalid drill tolerance");
            tolerances[name] = "+/-" + number(v.num_val);
        }
        for (const auto& [net, v] : field(j, "impedance_ohm", Kind::Object).obj_val) {
            require(!net.empty() && v.num_val > 0, "Invalid impedance rule");
            targets[net] = v.num_val;
        }
        dimensions = field(j, "dimensions", Kind::Array).arr_val;
        callouts = field(j, "callouts", Kind::Array).arr_val;
    }
};

struct Page {
    schematic::Sheet sheet;
    std::vector<schematic::Stroke> glyphs;

    explicit Page(const std::string& name) { sheet.path = name; }

    void line(const std::string& id, Point a, Point b, double pen = 0.25) {
        sheet.strokes.push_back({schematic::Ink::Symbol, {a, b}, pen});
        sheet.strokes.back().id = id;
    }

    void box(const std::string& id, Point a, Point b, double pen = 0.25) {
        line(id, a, {a.x, b.y}, pen);
        line(id, {a.x, b.y}, b, pen);
        line(id, b, {b.x, a.y}, pen);
        line(id, {b.x, a.y}, a, pen);
    }

    void label(const std::string& id, Point p, const std::string& text, double h = 2.2, double align = 0) {
        require(text.size() <= 1024, "Drawing label too long");
        sheet.texts.push_back({schematic::Ink::Label, p, text, h, false, align, 0.5,
                               {id, "", h * 0.82, h, h * 0.11}});
    }

    void audit(double width, double height, Strings& issues) {
        std::vector<DrawingBounds> bounds;
        glyphs.clear();
        const auto report = audit_sheet(sheet, bounds, &glyphs);
        for (const auto& c : report.collisions)
            issues.push_back(sheet.path + " collision: " + c.first + " / " + c.second);
        for (const auto& e : report.unavailable) issues.push_back(sheet.path + " " + e);
        for (const auto& b : bounds)
            if (b.left < 0 || b.right > width || b.top < 0 || b.bottom > height)
                issues.push_back(sheet.path + " outside sheet: " + b.id);
    }
};

std::string xml(std::string_view text) {
    std::string out;
    for (const unsigned char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c >= 32) out += static_cast<char>(c);
    }
    return out;
}

// Use only paths. Both outputs have the exact pen widths and glyphs of the audit.
struct Art {
    std::string svg, pdf;
    Records items;

    Art(const Page& page, const Template& t, std::vector<FabStroke>& preview) {
        const auto w = number(t.width), h = number(t.height);
        svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + w + "mm\" height=\"" + h +
              "mm\" viewBox=\"0 0 " + w + " " + h + "\" fill=\"none\" stroke-linecap=\"round\">\n";
        pdf = "2.834646 0 0 -2.834646 0 " + number(t.height * 72 / 25.4) + " cm 1 J\n";
        std::string last;
        unsigned rgb = 0;
        for (const auto* strokes : {&page.sheet.strokes, &page.glyphs}) {
            for (const auto& s : *strokes) {
                const std::string key = s.id + "\n" + number(s.width);
                const auto xy = [](Point p) { return number(p.x) + " " + number(p.y); };
                const auto a = xy(s.points.front()), b = xy(s.points.back());
                const auto id = s.ink == schematic::Ink::Label ? s.id.substr(0, s.id.find(' ')) : s.id;
                if (last != key) {
                    items[id] += key + "\n";
                    const bool paper = s.id.starts_with("clear/");
                    const bool alert = s.id.starts_with("DNP/") || s.id.starts_with("blocked");
                    const bool accent = s.id.starts_with("mark/") || s.id.starts_with("ply/");
                    rgb = paper ? 0xffffff : alert ? 0xac2519 : accent ? 0x006d70 : 0x182f45;
                    if (!last.empty()) svg += "\"/>\n";
                    svg += "<path data-ref=\"" + xml(s.id) + "\"";
                    if (s.ink == schematic::Ink::Label)
                        svg += " aria-label=\"" + xml(s.id.substr(id.size() + 1)) + "\"";
                    svg += " stroke=\"";
                    svg += paper ? "#ffffff" : alert ? "#ac2519" : accent ? "#006d70" : "#182f45";
                    svg += "\" stroke-width=\"" + number(s.width) + "\" d=\"";
                    pdf += paper ? "1 1 1 RG " : alert ? "0.67 0.15 0.1 RG " :
                           accent ? "0 0.43 0.44 RG " : "0.09 0.18 0.27 RG ";
                    pdf += number(s.width) + " w\n";
                    last = key;
                }
                const auto start = s.points.front(), end = s.points.back();
                preview.push_back({start.x, start.y, end.x, end.y, s.width, rgb});
                svg += "M" + a + "L" + b;
                pdf += a + " m " + b + " l S\n";
                items[id] += a + " " + b + "\n";
            }
        }
        svg += "\"/>\n</svg>\n";
    }
};

std::string document(const Template& t, const Strings& streams) {
    Strings objects{"<< /Type /Catalog /Pages 2 0 R >>", ""};
    std::string kids;
    for (const auto& stream : streams) {
        const auto n = objects.size() + 1;
        kids += std::to_string(n) + " 0 R ";
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + number(t.width * 72 / 25.4) +
                          " " + number(t.height * 72 / 25.4) + "] /Resources << >> /Contents " +
                          std::to_string(n + 1) + " 0 R >>");
        objects.push_back("<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream");
    }
    objects[1] = "<< /Type /Pages /Count " + std::to_string(streams.size()) + " /Kids [" + kids + "] >>";
    const auto size = std::to_string(objects.size() + 1);
    std::string pdf = "%PDF-1.4\n", xref = "xref\n0 " + size + "\n0000000000 65535 f \n";
    std::size_t n = 0;
    for (const auto& obj : objects) {
        const auto offset = std::to_string(pdf.size());
        require(offset.size() <= 10, "PDF is too large");
        xref += std::string(10 - offset.size(), '0') + offset + " 00000 n \n";
        pdf += std::to_string(++n) + " 0 obj\n" + obj + "\nendobj\n";
    }
    return pdf + xref + "trailer\n<< /Size " + size + " /Root 1 0 R >>\nstartxref\n" +
           std::to_string(pdf.size()) + "\n%%EOF\n";
}

std::string token(std::string_view s) {
    std::string result;
    for (const unsigned char c : s) {
        if (c <= 32 || c == '%' || c == '/') {
            constexpr char hex[] = "0123456789ABCDEF";
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        } else result += static_cast<char>(c);
    }
    return result;
}

struct Row {
    std::string id, text;
    std::size_t symbol = 0;
    double band = 0;
};
using Rows = std::vector<Row>;

struct Hole {
    Shape cut;
    std::string tool;
};

// Index by source object, never by position, drill tool or displayed reference.
struct Data {
    Box bounds;
    std::map<std::string, Vec2> anchors;
    std::map<std::string, Hole> holes;
    std::map<std::string, std::size_t> symbols;
    std::map<std::string, Rows> tables;
    std::map<std::string, const KiCadFootprint*> footprints;
    Records bindings;
    std::map<std::string, Strings> sources;
    Strings issues;

    void anchor(const std::string& id, Vec2 p) {
        require(anchors.emplace(id, p).second, "Ambiguous datum " + id);
    }

    void outline(const KiCadPcb& pcb) {
        std::vector<Box> skipped;
        const auto edges = detail::board_edges(pcb, skipped);
        if (!skipped.empty() || detail::density_contours(pcb).empty()) {
            issues.emplace_back("Board outline unknown");
            return;
        }
        for (const auto& e : edges) {
            bounds.add(e.a);
            bounds.add(e.b);
            if (!e.mid) continue;
            // Include the circular extrema on this sweep, not the chord bounds.
            const auto u = *e.mid - e.a, v = e.b - e.a;
            const double det = 2 * cross(u, v);
            require(det != 0, "Degenerate board arc");
            const auto c = e.a + Vec2{dot(u, u) * v.y - dot(v, v) * u.y,
                                      dot(v, v) * u.x - dot(u, u) * v.x} * (1 / det);
            const auto r = norm(e.a - c);
            for (auto d : {Vec2{r, 0}, Vec2{-r, 0}, Vec2{0, r}, Vec2{0, -r}})
                if (cross(v, c + d - e.a) * det <= 0) bounds.add(c + d);
        }
        require(!bounds.empty() && bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0, "Invalid board extent");
        anchor("left", {bounds.x0, bounds.y0});
        anchor("right", {bounds.x1, bounds.y0});
        anchor("top", {bounds.x0, bounds.y0});
        anchor("bottom", {bounds.x0, bounds.y1});
        sources["width"] = {"left", "right"};
        sources["height"] = {"top", "bottom"};
        for (const auto& item : pcb.root.items) {
            const auto* layer = item.find("layer");
            const auto* uuid = item.find("uuid");
            if (!uuid || !layer || layer->atom_at(1) != "Edge.Cuts") continue;
            for (const auto* key : {"start", "end", "center"})
                if (const auto* p = item.find(key))
                    anchor("edge:" + uuid->atom_at(1) + ":" + key,
                           {p->number_at(1) * 1000, p->number_at(2) * 1000});
        }
    }

    static void check_drill(const KiCadSExpr& node) {
        const auto* at = node.find("at");
        require(at && at->size() >= 3 && node.find_all("drill").size() <= 1, "Missing position or duplicate drill");
        if (const auto* drill = node.find("drill")) {
            const bool slot = drill->size() > 1 && drill->atom_at(1) == "oval";
            const auto count = slot ? 4U : 2U;
            require(drill->size() >= count && (!slot || node.head() == "pad"), "Incomplete drill");
            for (std::size_t i = count; i < drill->size(); ++i)
                require(drill->items[i].is_list, "Ambiguous drill dimensions");
        }
        for (const auto* key : {"backdrill", "tertiary_drill", "front_post_machining", "back_post_machining",
                                 "counterbore", "countersink"})
            require(!node.find(key), "Unsupported secondary drill");
    }

    void drills(const KiCadPcb& pcb, const Template& t) {
        std::map<std::string, Strings> groups;
        auto add = [&](const std::string& id, const Shape& cut, const std::string& plating,
                       const std::string& span) {
            require(cut.r > 0 && !id.ends_with(':'), "Missing drill size or UUID");
            anchor(id, (cut.a + cut.b) * 0.5);
            const double travel = norm(cut.b - cut.a);
            const auto size = travel > 0 ? "slot " + mm(2 * cut.r) + " x " + mm(2 * cut.r + travel)
                                         : "round " + mm(2 * cut.r);
            const auto tool = plating + "  " + span + "  " + size + " mm  tolerance " +
                              (t.tolerances.contains(plating) ? t.tolerances.at(plating) : "unknown");
            holes.emplace(id, Hole{cut, tool});
            groups[tool].push_back(id);
        };
        const auto layers = pcb.copper_layer_names();
        require(layers.size() >= 2, "Missing copper layers");
        for (const auto& v : pcb.vias) {
            check_drill(pcb.root.items.at(v.top_level_index));
            require(v.span_layers.size() >= 2 && std::find(layers.begin(), layers.end(), v.start_layer) != layers.end() &&
                    std::find(layers.begin(), layers.end(), v.end_layer) != layers.end(), "Unknown via span");
            add("via:" + v.uuid, Shape::capsule(v.position_um, v.position_um, v.drill_um / 2),
                "PTH", v.span_layers.front() + "-" + v.span_layers.back());
        }
        for (const auto& fp : pcb.footprints) {
            require(!fp.uuid.empty() && footprints.emplace(fp.uuid, &fp).second, "Missing or duplicate footprint UUID");
            anchor("part:" + fp.uuid, fp.position_um);
            const auto& node = pcb.root.items.at(fp.top_level_index);
            require(node.find("at") && node.find("at")->size() >= 3 && node.find_all("pad").size() == fp.pads.size(),
                    "Incomplete footprint");
            require(!node.find("dnp"), "Use the saved assembly attributes for DNP");
            for (const auto* pad : node.find_all("pad")) check_drill(*pad);
            for (const auto& p : fp.pads) {
                const auto cut = p.hole_shape_world();
                const bool npth = p.pad_type == "np_thru_hole";
                require(cut.has_value() == (npth || p.pad_type == "thru_hole"), "Invalid pad drill");
                if (!cut) continue;
                require(p.drill_size_um.x > 0 && p.drill_size_um.y > 0, "Invalid drill size");
                bindings["pad:" + p.uuid] = "part:" + fp.uuid;
                add("pad:" + p.uuid, *cut, npth ? "NPTH" : "PTH", layers.front() + "-" + layers.back());
            }
        }
        auto& table = tables["drills"];
        for (auto& [tool, ids] : groups) {
            std::sort(ids.begin(), ids.end());
            const auto code = symbols.size() + 1;
            require(code <= 255, "Too many drill symbols");
            symbols.emplace(tool, code);
            const auto key = "tool/" + token(tool);
            table.push_back({key, "T" + std::to_string(code) + "  " + tool +
                             "  count " + std::to_string(ids.size()), code});
            sources[key] = std::move(ids);
        }
        table.push_back({"drill-total", "Total holes including slots  " + std::to_string(holes.size())});
    }

    void stackup(const KiCadPcb& pcb) {
        const auto& s = pcb.stackup;
        auto& rows = tables["stackup"];
        std::map<std::pair<int, int>, Row> plies;
        bool known = s.has_stackup && s.copper_layers.size() == pcb.copper_layer_names().size();
        double total = 0;
        auto ply = [&](int index, int sub, const std::string& name, const std::string& material,
                       std::optional<double> thickness) {
            const bool valid = thickness && *thickness > 0;
            known &= valid;
            if (valid) total += *thickness;
            const auto text = name + "  " + material + "  " + (valid ? mm(*thickness) + " mm" : "unknown");
            plies[{index, sub}] = {"ply/" + token(name) + "/" + std::to_string(sub), text, 0,
                                    valid ? *thickness : 0};
        };
        const auto copper = pcb.copper_layer_names();
        for (std::size_t i = 0; i < s.copper_layers.size(); ++i) {
            const auto& c = s.copper_layers[i];
            known &= i < copper.size() && c.canonical_name == copper[i];
            if (i && s.dielectrics_between(s.copper_layers[i - 1].canonical_name, c.canonical_name).empty())
                known = false;
            ply(c.stackup_index, 0, c.canonical_name, "copper", c.thickness_um);
        }
        for (const auto& d : s.dielectrics)
            ply(d.stackup_index, d.sublayer_index, d.name, d.type + " " + d.material +
                "  Er " + (d.epsilon_r ? number(*d.epsilon_r) : "unknown"), d.thickness_um);
        for (const auto& m : s.solder_masks) ply(m.stackup_index, 0, m.name, m.material, m.thickness_um);
        for (const auto& [order, row] : plies) {
            require(!sources.contains(row.id), "Duplicate stackup ply " + row.id);
            sources[row.id] = {row.id};
            rows.push_back(row);
        }
        rows.push_back({"thickness", "Ply sum including stated masks  " + (known ? mm(total) + " mm" : "unknown")});
        if (!known) issues.emplace_back("Stackup thickness unknown");
        else if (s.board_thickness_um && mm(*s.board_thickness_um) != mm(total))
            issues.push_back("Ply sum differs from board thickness " + mm(*s.board_thickness_um) + " mm");
    }

    void impedance(const KiCadPcb& pcb, const Template& t) {
        auto& rows = tables["impedance"];
        rows.push_back({"model", "Single-ended. Assume solid adjacent reference planes. Ignore solder mask."});
        if (t.targets.empty()) rows.push_back({"rules", "No controlled nets specified."});
        std::set<std::string> tracks;
        for (const auto& [net, target] : t.targets) {
            std::map<std::pair<std::string, double>, Strings> groups;
            auto add = [&](const KiCadSegment& track) {
                if (track.net_name != net) return;
                require(track.width_um > 0 && !track.uuid.empty(), "Missing track width or UUID");
                require(tracks.insert(track.uuid).second, "Duplicate controlled track UUID");
                groups[{track.layer, track.width_um}].push_back("track:" + track.uuid);
            };
            for (const auto& track : pcb.segments) add(track);
            for (const auto& arc : pcb.arcs) add(arc);
            if (groups.empty()) issues.push_back("Missing controlled track " + net);
            for (auto& [key, ids] : groups) {
                const auto& [layer, width] = key;
                std::sort(ids.begin(), ids.end());
                const auto id = "trace/" + token(net) + "/" + token(layer) + "/" + mm(width);
                sources[id] = std::move(ids);
                ImpedanceLayerGeometry geometry;
                Strings missing;
                std::string why;
                ImpedanceSolveResult z;
                if (extract_layer_impedance_geometry(pcb.stackup, layer, geometry, missing, why))
                    z = solve_impedance(geometry, width);
                if (!z.ok) issues.push_back("Impedance unknown for " + net + " on " + layer);
                rows.push_back({id, net + "  " + layer + "  width " + mm(width) + " mm  target " + number(target) +
                                " ohm  estimate " + (z.ok ? number(z.z0_ohm) + " ohm  " + z.equation_id : "unknown")});
            }
        }
    }
};

// Each spoke represents one bit of the tool number. The chart uses the
// same orientation and size as the map, independent of board scale.
void symbol(Page& p, const std::string& id, Point center, std::size_t code) {
    p.box(id, center - Point{0.55, 0.55}, center + Point{0.55, 0.55});
    for (unsigned i = 0; i < 8; ++i) {
        if (!(code & (std::size_t{1} << i))) continue;
        const auto d = rotate({1, 0}, i * 45.0);
        p.line(id, center + Point{d.x, d.y} * 0.65, center + Point{d.x, d.y} * 2.1, 0.35);
    }
}

struct View {
    Box b;
    double scale;
    Point center;
    bool rear;

    View(const Box& bounds, const Template& t, bool back) : b(bounds), rear(back) {
        const double w = t.width - 150, h = t.height - 94;
        scale = std::min(w / (b.x1 - b.x0), h / (b.y1 - b.y0));
        center = {36 + w / 2, 48 + h / 2};
    }

    Point operator()(Vec2 v) const {
        return center + Point{(v.x - (b.x0 + b.x1) / 2) * (rear ? -scale : scale),
                              (v.y - (b.y0 + b.y1) / 2) * scale};
    }
};

void dimensions(Page& p, const View& view) {
    const auto& b = view.b;
    const auto a = view({b.x0, b.y0}), z = view({b.x1, b.y1});
    const double x = a.x - 8, y = a.y - 8;
    p.line("width", {a.x, y}, {z.x, y});
    p.line("height", {x, a.y}, {x, z.y});
    for (const double u : {a.x, z.x}) {
        p.line("width", {u, y - 2}, {u, a.y - 1});
        p.line("width", {u - 1, y + 1}, {u + 1, y - 1});
    }
    for (const double v : {a.y, z.y}) {
        p.line("height", {x - 2, v}, {a.x - 1, v});
        p.line("height", {x - 1, v + 1}, {x + 1, v - 1});
    }
    p.label("width", {(a.x + z.x) / 2, y - 4}, mm(b.x1 - b.x0) + " mm", 2.2, 0.5);
    p.label("height", {x - 3, (a.y + z.y) / 2}, mm(b.y1 - b.y0) + " mm", 2.2, 1);
}

void part_shape(Page& p, const View& view, const KiCadPcb& pcb, const KiCadFootprint& fp,
                const std::string& id, bool dnp, Strings& issues) {
    const auto world = [&](Vec2 v) { return fp.position_um + rotate(v, -fp.rotation_deg); };
    const auto layer = view.rear ? "B.Fab" : "F.Fab";
    bool body = false;
    for (const auto& node : pcb.root.items.at(fp.top_level_index).items) {
        const auto shape = detail::read_outline_shape(node, world, layer);
        if (shape.kind == detail::OutlineShape::Kind::Unsupported) issues.push_back("Unsupported body " + id);
        for (const auto& edge : detail::outline_segments(shape, 0)) {
            p.line(id, view(edge.a), view(edge.b), 0.35);
            body = true;
        }
    }
    if (!body) {
        issues.push_back("Body outline unknown for " + id);
        const auto c = view(fp.position_um);
        p.box(id, c - Point{1, 1}, c + Point{1, 1});
    }
    if (dnp) {
        const auto c = view(fp.position_um);
        p.line(id, c - Point{3, 3}, c + Point{3, 3}, 0.7);
        p.line(id, c - Point{3, -3}, c + Point{3, -3}, 0.7);
    }
    std::map<std::string, Vec2> markers;
    for (const auto& pad : fp.pads) {
        const auto& pin = pad.pad_number;
        if (pin == "1" || pin == "+" || pin == "-" || pin == "K" || pin == "A")
            markers.emplace(pin + "/" + pad.uuid + "/" + mm(pad.local_position_um.x) + "/" +
                            mm(pad.local_position_um.y), pad.position_um);
    }
    for (const auto& [key, pos] : markers) {
        const auto c = view(pos);
        const auto marker = "mark/" + id + "/" + key;
        if (key.starts_with("1/")) {
            p.line(marker, c + Point{-1, 1}, c + Point{1, 1}, 0.4);
            p.line(marker, c + Point{-1, 1}, c + Point{0, -1}, 0.4);
            p.line(marker, c + Point{1, 1}, c + Point{0, -1}, 0.4);
        } else {
            p.line(marker, c - Point{1, 0}, c + Point{1, 0}, 0.45);
            if (key.starts_with("+/") || key.starts_with("A/"))
                p.line(marker, c - Point{0, 1}, c + Point{0, 1}, 0.45);
        }
    }
}

struct Leader {
    std::string id, label;
    Vec2 anchor;
    const AssemblyPart* part = nullptr;
    std::optional<Vec2> from = {};
    bool horizontal = false;
};

using Leaders = std::map<std::string, std::vector<Leader>>;

void annotations(const Template& t, const AssemblyVariantReport& assembly, Data& data, Leaders& leaders) {
    std::set<std::string> refs;
    for (const auto& part : assembly.parts) {
        require((part.layer == "F.Cu" || part.layer == "B.Cu") && !part.reference.empty() &&
                refs.insert(part.reference).second, "Ambiguous assembly side or reference");
        const auto& node = *data.footprints.at(part.uuid);
        require(part.dnp_source.starts_with("variant[") || part.dnp == node.dnp,
                "Ambiguous DNP state for " + part.reference);
        require(part.package == node.library_id, "Variant changes the saved package on " + part.reference);
        const auto key = "part:" + part.uuid;
        data.bindings[key] = part.path;
        data.sources["bom/" + token(part.uuid)] = {key};
        const std::string fit = part.dnp ? "DNP" : "FIT";
        const auto id = fit + "/" + token(part.uuid);
        const auto face = part.layer == "F.Cu" ? "top" : "bottom";
        leaders[face].push_back({id, part.reference + "  " + fit, part.position_um, &part});
        data.tables["bom"].push_back({"bom/" + token(part.uuid), part.reference + "  " + fit + "  " +
            part.value + "  " + part.package + "  " + part.mpn + (part.in_bom ? "" : "  excluded from BOM")});
    }
    for (const auto& j : t.dimensions) {
        keys(j, {"id", "axis", "from", "to"});
        const auto id = "dimension/" + token(value(j, "id"));
        const auto axis = value(j, "axis"), a = value(j, "from"), b = value(j, "to");
        const bool x = axis == "x";
        require((x || axis == "y") && !id.ends_with('/') && data.bindings.emplace(id, json(Strings{axis, a, b})).second,
                "Invalid or duplicate dimension " + id);
        for (const auto& ref : {a, b})
            require(x ? ref != "top" && ref != "bottom" : ref != "left" && ref != "right", "Wrong datum axis");
        if (!data.anchors.contains(a) || !data.anchors.contains(b) || data.bounds.empty()) {
            data.issues.push_back("Orphaned dimension " + id + " " + a + " " + b);
            continue;
        }
        const auto u = data.anchors.at(a), v = data.anchors.at(b);
        const auto delta = v - u;
        leaders["outline"].push_back({id, value(j, "id") + "  " + axis + "  " +
            mm(std::abs(x ? delta.x : delta.y)) + " mm", v, nullptr, u, x});
    }
    for (const auto& j : t.callouts) {
        keys(j, {"id", "anchor", "text"});
        const auto id = "note/" + token(value(j, "id")), anchor = value(j, "anchor"), text = value(j, "text");
        require(!id.ends_with('/') && !text.empty() && data.bindings.emplace(id, anchor).second,
                "Invalid or duplicate callout " + id);
        if (!data.anchors.contains(anchor)) {
            data.issues.push_back("Orphaned callout " + id + " " + anchor);
            continue;
        }
        std::string face = "outline";
        if (anchor.starts_with("part:")) face = data.footprints.at(anchor.substr(5))->layer == "B.Cu" ? "bottom" : "top";
        leaders[face].push_back({id, text, data.anchors.at(anchor)});
    }
}

void leader(Page& page, const View& view, const Leader& l, Point end) {
    auto tip = view(l.anchor);
    if (l.from) {
        const auto a = view(*l.from);
        const Point elbow = l.horizontal ? Point{a.x, tip.y} : Point{tip.x, a.y};
        page.line(l.id, a, elbow, 0.15);
        page.line(l.id, elbow, tip, 0.4);
        for (auto v : {elbow, tip}) page.line(l.id, v - Point{1, -1}, v + Point{1, -1});
        tip = (elbow + tip) * 0.5;
    }
    page.line(l.id, tip, end, 0.16);
    page.line(l.id, tip, tip + Point{0.01, 0}, 0.9);
    page.label(l.id, end + Point{2, 0}, l.label);
}

std::string page_name(const std::string& base, std::size_t index) {
    return index == 0 ? base : base + "-" + std::to_string(index + 1);
}

std::vector<Page> layout(const KiCadPcb& pcb, const Template& t, Data& data, Leaders& leaders) {
    const auto capacity = static_cast<std::size_t>((t.height - 62) / 8);
    std::vector<Page> pages;
    const auto cuts = detail::read_edge_cuts(pcb);
    for (const auto& name : t.views) {
        auto& list = leaders[name];
        std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            return a.anchor.y < b.anchor.y;
        });
        for (std::size_t first = 0; first == 0 || first < list.size(); first += capacity) {
            auto& page = pages.emplace_back(page_name(name, first / capacity));
            if (data.bounds.empty()) {
                page.label("unknown", {15, 32}, "Board outline unknown");
                break;
            }
            const View view(data.bounds, t, name == "bottom");
            for (const auto& s : cuts.segments) page.line("edge", view(s.a), view(s.b), 0.4);
            if (name == "outline") dimensions(page, view);
            if (name == "drill") {
                if (data.symbols.size() < capacity) {
                    page.label("legend", {t.width - 96, 31}, "Tool     /     Plating, span and size");
                    for (const auto& [tool, code] : data.symbols) {
                        const auto id = "legend/T" + std::to_string(code);
                        const double y = 31 + 8.0 * code;
                        symbol(page, id, {t.width - 94, y}, code);
                        page.label(id, {t.width - 89, y}, "T" + std::to_string(code) + "   " +
                                   tool.substr(0, tool.find("  tolerance")), 1.9);
                    }
                }
                for (const auto& [id, hole] : data.holes) {
                    const auto& cut = hole.cut;
                    const auto a = view(cut.a), b = view(cut.b);
                    const auto code = data.symbols.at(hole.tool);
                    const double width = cut.r * 2 * view.scale;
                    page.line(id, a, b, width);
                    if (width > 0.5) page.line("clear/" + id, a, b, width - 0.4);
                    symbol(page, "mark/" + id + "/T" + std::to_string(code), (a + b) * 0.5, code);
                }
            }
            if (name == "top" || name == "bottom")
                page.label("legend", {12, 23}, "Triangle = pin 1    + = positive or A    - = negative or K    X = DNP");
            double previous = 0;
            for (std::size_t i = first; i < std::min(first + capacity, list.size()); ++i) {
                const auto& l = list[i];
                if (l.part) part_shape(page, view, pcb, *data.footprints.at(l.part->uuid), l.id, l.part->dnp, data.issues);
                const auto count = std::min(capacity, list.size() - first);
                const double y = view(l.anchor).y;
                const double low = 31 + 8.0 * (i - first);
                const double high = t.height - 35 - 8.0 * (count - (i - first) - 1);
                const double row = std::clamp(y - 12, std::max(low, previous + 8), high);
                leader(page, view, l, {t.width - 96, row});
                previous = row;
            }
        }
    }
    auto names = t.tables;
    names.emplace_back("notes");
    for (const auto& name : names) {
        const auto& rows = data.tables[name];
        for (std::size_t first = 0; first == 0 || first < rows.size(); first += capacity) {
            auto& page = pages.emplace_back(page_name(name, first / capacity));
            if (rows.empty()) page.label("empty", {15, 31}, "None");
            double sum = 0;
            for (std::size_t i = first; i < std::min(first + capacity, rows.size()); ++i) sum += rows[i].band;
            double top = 27;
            for (std::size_t i = first; i < std::min(first + capacity, rows.size()); ++i) {
                const auto& row = rows[i];
                const double y = 31 + 8.0 * (i - first);
                page.line("rule", {name == "stackup" ? 61.0 : 12.0, y + 4}, {t.width - 12, y + 4}, 0.12);
                if (row.symbol) symbol(page, row.id, {22, y}, row.symbol);
                if (row.band > 0) {
                    const double h = row.band / sum * (t.height - 64);
                    page.box(row.id, {15, top}, {46, top + h}, 0.15);
                    if (row.text.find("  copper  ") != std::string::npos)
                        page.line(row.id, {15, top + h / 2}, {46, top + h / 2}, h);
                    page.line(row.id, {46, top + h / 2}, {60, y}, 0.15);
                    top += h;
                }
                page.label(row.id, {name == "stackup" ? 63.0 : 34.0, y}, row.text);
            }
        }
    }
    return pages;
}

void compare_bindings(const Json& approved, Data& data) {
    require(field(approved, "releasable", Kind::Bool).bool_val, "Cannot approve a blocked drawing");
    std::set<std::string> present;
    for (const auto& [row, ids] : data.sources) present.insert(ids.begin(), ids.end());
    for (const auto& [row, ids] : field(approved, "sources", Kind::Object).obj_val) {
        require(ids.kind == Kind::Array, "Invalid approved source list");
        for (const auto& id : ids.arr_val)
            if (!present.contains(id.str_val)) data.issues.push_back("Orphaned table source " + row + " " + id.str_val);
    }
    for (const auto& [key, old] : field(approved, "bindings", Kind::Object).obj_val) {
        const auto now = data.bindings.find(key);
        if (now == data.bindings.end()) data.issues.push_back("Orphaned callout " + key);
        else if (now->second != old.str_val) data.issues.push_back("Stale binding " + key);
    }
}

void compare_items(const Json& approved, const Records& items, Strings& changed) {
    const auto& old = field(approved, "items", Kind::Object).obj_val;
    for (const auto& [id, digest] : items) {
        if (!old.contains(id) || old.at(id).str_val != digest) changed.push_back(id);
    }
    for (const auto& [id, unused] : old)
        if (!items.contains(id)) changed.push_back(id);
}

void title(Page& p, const Template& t, const std::string& revision, const std::string& digest) {
    const auto name = p.sheet.path;
    const bool assembly = name.starts_with("top") || name.starts_with("bottom") || name.starts_with("bom");
    p.box("frame", {6, 6}, {t.width - 6, t.height - 6}, 0.4);
    static const Records headings{
        {"outline", "Outline and dimensions"}, {"drill", "Drill map"}, {"drills", "Drill symbol chart"},
        {"stackup", "Layer stackup"}, {"impedance", "Controlled impedance"}, {"notes", "Notes and revision history"},
        {"top", "Top view"}, {"bottom", "Bottom view (mirrored)"}, {"bom", "Variant parts list"}};
    const auto base = name.substr(0, name.find('-'));
    p.label("heading", {12, 12}, (assembly ? "ASSEMBLY   /   " : "FABRICATION   /   ") +
            headings.at(base) + name.substr(base.size()), 3.1);
    p.line("frame", {6, 18}, {t.width - 6, 18});
    p.line("frame", {6, t.height - 26}, {t.width - 6, t.height - 26});
    p.label("title", {12, t.height - 20}, t.title + "    REV " + revision +
            "    VARIANT " + (t.variant.empty() ? "base" : t.variant), 2.6);
    p.label("input", {12, t.height - 11}, "Input SHA-256 (ordered)  " + digest, 1.9);
    p.label("units", {t.width - 12, t.height - 11}, "mm   /   Do not scale", 1.9, 1);
}

}  // namespace

FabDrawings make_fab_drawings(std::string_view board, std::string_view drawing_template,
                              std::string_view approved_record) {
    const Template t(parse(drawing_template));
    const auto pcb = read_kicad_pcb(board);
    AssemblyVariantOptions options;
    options.variant = t.variant;
    options.project_json = "{}";
    const auto assembly = audit_assembly_variant(pcb, options);
    const auto digest = input_sha256(ordered_input(pcb, pcb.root));
    Data data;
    data.outline(pcb);
    data.drills(pcb, t);
    data.stackup(pcb);
    data.impedance(pcb, t);
    Leaders leaders;
    annotations(t, assembly, data, leaders);
    const auto revision = assembly.revision.empty() ? "unknown" : assembly.revision;
    if (assembly.revision.empty()) data.issues.emplace_back("Board revision unknown");
    auto& notes = data.tables["notes"];
    for (std::size_t i = 0; i < t.notes.size(); ++i) {
        const auto n = std::to_string(i + 1);
        notes.push_back({"fab-note/" + n, n + ".  " + t.notes[i]});
    }
    notes.push_back({"revision", "Current revision  " + revision});
    for (std::size_t i = 0; i < t.revisions.size(); ++i)
        notes.push_back({"history/" + std::to_string(i), t.revisions[i]});

    Json approved;
    std::string baseline = "null";
    if (!approved_record.empty()) {
        approved = parse(approved_record);
        compare_bindings(approved, data);
        baseline = json(Records{{"board_sha256", value(approved, "board_sha256")},
                                {"revision", value(approved, "revision")}, {"variant", value(approved, "variant")}});
    }
    auto pages = layout(pcb, t, data, leaders);
    for (auto& p : pages) {
        title(p, t, revision, digest);
        p.audit(t.width, t.height, data.issues);
    }
    FabDrawings result;
    result.width_mm = t.width;
    result.height_mm = t.height;
    result.issues = std::move(data.issues);
    Strings streams;
    Records items, labels;
    for (auto& page : pages) {
        if (!result.releasable()) {
            page.label("blocked", {t.width - 12, 12}, "BLOCKED - DO NOT RELEASE", 3, 1);
            Strings ignored;
            page.audit(t.width, t.height, ignored);
        }
        Art art(page, t, result.strokes[page.sheet.path]);
        const auto& name = page.sheet.path;
        for (const auto& [id, ink] : art.items) items[name + "/" + id] = input_sha256(ink);
        for (const auto& text : page.sheet.texts) labels[name + "/" + text.style.id] = text.value;
        result.svg.emplace(name, std::move(art.svg));
        streams.push_back(std::move(art.pdf));
    }
    result.pdf = document(t, streams);
    if (!approved_record.empty()) compare_items(approved, items, result.changed);
    std::string sources = "{";
    for (const auto& [row, ids] : data.sources) {
        if (sources.size() > 1) sources += ',';
        sources += plot_json_string(row) + ":" + json(ids);
    }
    sources += '}';
    result.record = "{\"schema_version\":1,\"releasable\":" + std::string(result.releasable() ? "true" : "false") +
        ",\"board_sha256\":" + plot_json_string(assembly.board_sha256) +
        ",\"ordered_sha256\":" + plot_json_string(digest) +
        ",\"template_sha256\":" + plot_json_string(input_sha256(drawing_template)) +
        ",\"revision\":" + plot_json_string(revision) + ",\"variant\":" + plot_json_string(t.variant) +
        ",\"approved\":" + baseline + ",\"issues\":" + json(result.issues) + ",\"changed\":" + json(result.changed) +
        ",\"sources\":" + sources + ",\"bindings\":" + json(data.bindings) +
        ",\"labels\":" + json(labels) + ",\"items\":" + json(items) + "}\n";
    return result;
}

}  // namespace kr
