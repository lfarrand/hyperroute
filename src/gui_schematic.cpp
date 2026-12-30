// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_schematic.hpp"
#include "gui_runner.hpp"

#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>

namespace kr::schematic {
namespace {
namespace fs = std::filesystem;
using Node = KiCadSExpr;
constexpr double tau = 2 * std::numbers::pi;

const Node& child(const Node& n, std::string_view key) {
    if (auto* p = n.find(key)) return *p;
    throw std::invalid_argument("Missing " + std::string(key) + " in " + n.head());
}

std::string field(const Node& n, std::string_view key, const std::string& fallback = {}) {
    const auto* p = n.find(key);
    return p ? p->atom_at(1) : fallback;
}

double number(const Node& n, std::size_t i) {
    const double v = n.number_at(i);
    if (!std::isfinite(v) || std::abs(v) > 1e6) throw std::invalid_argument("Invalid dimension");
    return v;
}

Point xy(const Node& n) { return {number(n, 1), number(n, 2)}; }

double dimension(const Node& n, std::string_view key, double fallback) {
    const auto* p = n.find(key);
    return p ? number(*p, 1) : fallback;
}

int integer(std::string_view s) {
    int value = 0;
    const auto end = s.data() + s.size();
    const auto result = std::from_chars(s.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || value < 0)
        throw std::invalid_argument("Invalid unit or body style");
    return value;
}

bool flag(const Node& n, std::string_view key) {
    if (auto* p = n.find(key)) return p->size() == 1 || p->atom_at(1) == "yes";
    return std::any_of(n.items.begin(), n.items.end(), [&](const Node& item) {
        return !item.is_list && !item.quoted && item.atom == key;
    });
}

bool hidden(const Node& n) {
    return flag(n, "hide") || (n.find("effects") && flag(*n.find("effects"), "hide"));
}

std::string property(const Node& n, std::string_view key) {
    for (auto* p : n.find_all("property"))
        if (p->atom_at(1) == key) return p->atom_at(2);
    return {};
}

double angle(const Node& at) { return at.size() > 3 ? number(at, 3) : 0; }

Point rotate(Point p, double degrees) {
    const double a = degrees * tau / 360;
    return {p.x * std::cos(a) - p.y * std::sin(a), p.x * std::sin(a) + p.y * std::cos(a)};
}

struct Transform {
    Point origin;
    double degrees = 0;
    double sx = 1, sy = 1;

    Point operator()(Point p) const {
        // KiCad rotates in library space, then reflects about the sheet axes.
        const Point r = rotate(p, degrees);
        return origin + Point{r.x * sx, r.y * sy};
    }
};

double height(const Node& n) {
    const auto* effects = n.find("effects");
    const auto* font = effects ? effects->find("font") : nullptr;
    return font && font->find("size") ? number(*font->find("size"), 1) : 1.27;
}

void text(Sheet& sheet, const Node& n, Ink ink, std::string value, Transform tr = {},
          const std::string& owner = {}) {
    if (hidden(n) || value.empty() || value == "~") return;
    const auto& at = child(n, "at");
    const auto* effects = n.find("effects");
    const auto* j = effects ? effects->find("justify") : nullptr;
    const double degrees = angle(at) + tr.degrees;
    const bool vertical = std::fmod(std::abs(degrees), 180) == 90;
    double x = j && flag(*j, "left") ? 0 : j && flag(*j, "right") ? 1 : 0.5;
    double y = j && flag(*j, "top") ? 0 : j && flag(*j, "bottom") ? 1 : 0.5;
    // A placed field already has sheet coordinates. Only its orientation and
    // justification follow the unit. KiCad keeps the glyphs upright on reflection.
    auto pos = n.head() == "property" ? xy(at) : tr(xy(at));
    const auto h = height(n);
    if (!owner.empty()) {
        if (std::fmod(degrees + 360, 360) >= 180) {
            x = 1 - x;
            y = 1 - y;
        }
        if (vertical ? tr.sy > 0 : tr.sx < 0) x = 1 - x;
        if (vertical ? tr.sx < 0 : tr.sy > 0) y = 1 - y;
    }
    // Label coordinates mark the wire endpoint, not the glyph anchor.
    if (ink == Ink::Wire) {
        pos = pos + (vertical ? Point{-0.275 * h, 0} : Point{0, -0.275 * h});
    } else if (n.head() == "global_label") {
        const auto shape = field(n, "shape");
        const bool near = shape == "input" || shape == "bidirectional" || shape == "tri_state";
        const auto along = (near ? 1.125 : 0.375) * h * (x == 1 ? -1 : 1);
        pos = pos + rotate({along, h / 14}, vertical ? -90 : 0);
    }
    sheet.texts.push_back({ink, pos, std::move(value), h, vertical, x, y, drawing_text_style(n, owner, true)});
}

void warn(Sheet& sheet, std::string message) {
    if (std::find(sheet.issues.begin(), sheet.issues.end(), message) == sheet.issues.end())
        sheet.issues.push_back(std::move(message));
}

// A sheet pin points out of the box. Its matching label points into the child sheet.
Point port(Sheet& sheet, const Node& n, bool on_box) {
    const auto& at = child(n, "at");
    const auto h = height(n);
    const auto p = xy(at);
    const auto along = rotate({on_box ? -h : h, 0}, -angle(at));
    const Point across{-along.y, along.x};
    const auto shape = on_box ? n.atom_at(2) : field(n, "shape");
    const bool both = shape == "bidirectional" || shape == "tri_state";
    const bool near = both || shape == (on_box ? "output" : "input");
    const bool far = both || shape == (on_box ? "input" : "output");
    const auto first = p + along * (near ? 0.5 : 0.0);
    const auto last = p + along * (far ? 0.5 : 1.0);
    const auto ink = on_box ? Ink::Sheet : Ink::Label;
    sheet.strokes.push_back({ink, {p, first - across * 0.5, last - across * 0.5, p + along,
                                   last + across * 0.5, first + across * 0.5, p}});
    const auto vertical = std::abs(along.y) > std::abs(along.x);
    const auto align = (vertical ? -along.y : along.x) > 0 ? 0.0 : 1.0;
    if (!hidden(n))
        sheet.texts.push_back({ink, p + along * (on_box ? 1.25 : 1.15), n.atom_at(1), h, vertical, align, 0.5,
                               drawing_text_style(n, {}, true)});
    return p + along;
}

double length(Point p) { return std::hypot(p.x, p.y); }

void arc(Stroke& stroke, Point a, Point b, Point c) {
    const auto u = b - a, v = c - a;
    const double d = 2 * (u.x * v.y - u.y * v.x);
    if (std::abs(d) < 1e-12) throw std::invalid_argument("Invalid circular arc");
    const double uu = u.x * u.x + u.y * u.y, vv = v.x * v.x + v.y * v.y;
    const Point o = a + Point{(uu * v.y - vv * u.y) / d, (vv * u.x - uu * v.x) / d};
    stroke.points = {o};
    stroke.radius = length(a - o);
    if (d < 0) std::swap(a, c);
    stroke.start = std::atan2(a.y - o.y, a.x - o.x);
    stroke.end = std::atan2(c.y - o.y, c.x - o.x);
    if (stroke.end < stroke.start) stroke.end += tau;
}

void graphic(Sheet& sheet, const Node& n, Ink ink, Transform tr = {}, const std::string& owner = {}) {
    if (hidden(n)) return;
    const auto& kind = n.head();
    if (kind == "text") return text(sheet, n, ink, n.atom_at(1), tr, owner);
    Stroke s{ink, {}};
    s.id = drawing_object_id(n, owner);
    if (kind == "rectangle" || kind == "sheet") {
        const auto a = xy(child(n, kind == "sheet" ? "at" : "start"));
        const auto b = kind == "sheet" ? a + xy(child(n, "size")) : xy(child(n, "end"));
        s.points = {tr(a), tr({a.x, b.y}), tr(b), tr({b.x, a.y}), tr(a)};
    } else if (kind == "circle") {
        s.points = {tr(xy(child(n, "center")))};
        s.radius = number(child(n, "radius"), 1);
    } else if (kind == "arc") {
        arc(s, tr(xy(child(n, "start"))), tr(xy(child(n, "mid"))), tr(xy(child(n, "end"))));
    } else if (kind == "polyline" || kind == "wire" || kind == "bus") {
        for (auto* point : child(n, "pts").find_all("xy")) s.points.push_back(tr(xy(*point)));
        if (s.points.size() < 2) throw std::invalid_argument("Incomplete " + kind);
    } else if (kind == "bus_entry") {
        const auto p = xy(child(n, "at"));
        s.points = {p, p + xy(child(n, "size"))};
    } else if (kind == "junction") {
        s.points = {xy(child(n, "at"))};
        s.radius = dimension(n, "diameter", 0) / 2;
        if (s.radius <= 0) s.radius = 0.4572;
        s.fill = Fill::Solid;
    } else if (kind == "no_connect") {
        const auto p = xy(child(n, "at"));
        for (const Point d : {Point{0.635, 0.635}, Point{0.635, -0.635}})
            sheet.strokes.push_back({ink, {p - d, p + d}});
        return;
    } else {
        return warn(sheet, "Unsupported graphic: " + kind);
    }
    if (const auto* stroke = n.find("stroke")) {
        s.width = dimension(*stroke, "width", 0);
        const auto type = field(*stroke, "type", "default");
        if (type != "default" && type != "solid") warn(sheet, "Solid line in place of " + type);
    }
    if (s.width <= 0) s.width = ink == Ink::Bus ? 0.3048 : 0.1524;
    if (const auto* fill = n.find("fill")) {
        const auto type = field(*fill, "type", "none");
        if (type == "outline") s.fill = Fill::Solid;
        else if (type == "background") s.fill = Fill::Background;
        else if (type != "none") warn(sheet, "Unsupported fill: " + type);
    }
    sheet.strokes.push_back(std::move(s));
}

void pin(Sheet& sheet, const Node& n, const Node& lib, Transform tr, Pin identity, bool contacts) {
    if (!contacts && hidden(n)) return;
    const auto& at = child(n, "at");
    const auto& num = child(n, "number");
    const auto& name = child(n, "name");
    const auto start = xy(at);
    const auto end = start + rotate({number(child(n, "length"), 1), 0}, angle(at));
    const auto a = tr(start), b = tr(end);
    identity.contact = a;
    identity.body = b;
    identity.number = num.atom_at(1);
    identity.name = name.atom_at(1);
    identity.electrical_type = n.atom_at(1);
    sheet.pins.push_back(identity);
    if (hidden(n)) return;
    const auto owner = drawing_object_id(n, identity.symbol_id) + "/" + identity.number;
    const auto style = n.atom_at(2);
    const auto delta = b - a;
    const auto dir = length(delta) == 0 ? Point{1, 0} : delta * (1 / length(delta));
    const bool vertical = std::abs(dir.y) > 0.5;
    const Point up = vertical ? Point{-1, 0} : Point{0, -1};
    const auto mid = (a + b) * 0.5;
    const auto* numbers = lib.find("pin_numbers");
    const auto* names = lib.find("pin_names");
    if (!hidden(num) && (!numbers || !hidden(*numbers)) && !identity.number.empty() && identity.number != "~")
        sheet.texts.push_back({Ink::Label, mid + up * 0.15, identity.number, height(num), vertical, 0.5, 1,
                               drawing_text_style(num, owner, true)});
    if (!hidden(name) && (!names || !hidden(*names)) && !identity.name.empty() && identity.name != "~") {
        const double offset = names ? dimension(*names, "offset", 1.016) : 1.016;
        const double align = (vertical ? -dir.y : dir.x) > 0 ? 0 : 1;
        if (offset > 0)
            sheet.texts.push_back({Ink::Label, b + dir * offset, identity.name, height(name), vertical, align, 0.5,
                                   drawing_text_style(name, owner, true)});
        else
            sheet.texts.push_back({Ink::Label, mid - up * 0.15, identity.name, height(name), vertical, 0.5, 0,
                                   drawing_text_style(name, owner, true)});
    }
    const auto first = sheet.strokes.size();
    auto tip = b;
    if (style == "inverted" || style == "inverted_clock") {
        const double r = std::min(0.635, length(delta) / 2);
        sheet.strokes.push_back({Ink::Symbol, {b - dir * r}, 0.1524, Fill::None, r});
        tip = b - dir * (2 * r);
    }
    if (style == "clock" || style == "inverted_clock") {
        sheet.strokes.push_back({Ink::Symbol, {b + up, b + dir, b - up}});
    } else if (style != "line" && style != "inverted") {
        warn(sheet, "Unsupported pin style: " + style);
    }
    sheet.strokes.push_back({Ink::Symbol, {a, tip}});
    for (auto i = first; i < sheet.strokes.size(); ++i) sheet.strokes[i].id = owner;
}

// KiCad compares UUID values. Fold only hex digits, never project names or file paths.
std::string uuid_key(std::string value) {
    for (auto& c : value)
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return value;
}

const Node& instance(const Node& instances, const std::string& path, const std::string& project) {
    const auto groups = instances.find_all("project");
    // A standalone schematic can have a different filename from its project.
    // Only use a unique cross-project match if the named project is absent.
    const bool named = std::any_of(groups.begin(), groups.end(), [&](const Node* group) {
        return group->atom_at(1) == project;
    });
    const Node* match = nullptr;
    for (const auto* group : groups) {
        if (named && group->atom_at(1) != project) continue;
        for (const auto* p : group->find_all("path")) {
            if (uuid_key(p->atom_at(1)) != path) continue;
            if (match) throw std::invalid_argument("Ambiguous annotation for this sheet path.");
            match = p;
        }
    }
    if (!match) throw std::invalid_argument("No annotation for this sheet path.");
    return *match;
}

std::pair<int, int> body_id(std::string_view name) {
    const auto last = name.rfind('_');
    const auto prev = last == std::string_view::npos || !last ? std::string_view::npos : name.rfind('_', last - 1);
    if (prev == std::string_view::npos) throw std::invalid_argument("Invalid symbol body name");
    return {integer(name.substr(prev + 1, last - prev - 1)), integer(name.substr(last + 1))};
}

void symbol(Sheet& sheet, const Node& n, const std::map<std::string, const Node*>& symbols,
            const std::string& project, bool contacts) {
    const auto lib_id = field(n, "lib_name", field(n, "lib_id"));
    Pin id{};
    id.symbol_id = field(n, "uuid", drawing_object_id(n));
    if (const auto* instances = n.find("instances")) {
        const auto& path = instance(*instances, sheet.path, project);
        id.reference = child(path, "reference").atom_at(1);
        id.unit = integer(child(path, "unit").atom_at(1));
        if (id.reference.empty() || !id.unit) throw std::invalid_argument("Incomplete symbol annotation.");
    } else if (sheet.path.find('/', 1) != std::string::npos) {
        throw std::invalid_argument("No annotation for this child sheet.");
    } else {
        id.reference = property(n, "Reference");
        id.unit = integer(field(n, "unit", "1"));
    }
    const auto& at = child(n, "at");
    const auto mirror = field(n, "mirror");
    if (!mirror.empty() && mirror != "x" && mirror != "y") throw std::invalid_argument("Invalid mirror");
    Transform tr{xy(at), angle(at), mirror == "y" ? -1.0 : 1.0, mirror == "x" ? 1.0 : -1.0};
    const int style = integer(field(n, "body_style", field(n, "convert", "1")));
    const auto it = symbols.find(lib_id);
    bool multiple = false, found = false, common = false, specific = false;
    if (it == symbols.end()) {
        warn(sheet, "Missing library symbol: " + lib_id);
    } else {
        const auto& lib = *it->second;
        for (auto* part : lib.find_all("symbol")) {
            const auto [unit, variant] = body_id(part->atom_at(1));
            multiple |= unit > 1;
            specific |= unit != 0;
            if ((unit && unit != id.unit) || (variant && variant != style)) continue;
            common |= unit == 0;
            found |= unit == id.unit;
            for (const auto& g : part->items) {
                if (!g.is_list || g.head() == "unit_name") continue;
                if (g.head() == "pin") pin(sheet, g, lib, tr, id, contacts);
                else graphic(sheet, g, Ink::Symbol, tr, id.symbol_id);
            }
        }
        // Some single-unit symbols put all pins and graphics in the common body.
        if (!found && (specific || !common || id.unit != 1))
            warn(sheet, "Missing unit or body style for " + id.reference);
    }
    auto reference = id.reference;
    if (multiple && id.unit >= 1 && id.unit <= 26) reference += static_cast<char>('A' + id.unit - 1);
    for (auto* p : n.find_all("property"))
        text(sheet, *p, Ink::Label, p->atom_at(1) == "Reference" ? reference : p->atom_at(2), tr, id.symbol_id);
}

void scene(Sheet& sheet, const Node& root, const std::string& project, bool contacts = false) {
    std::map<std::string, const Node*> symbols;
    if (const auto* lib = root.find("lib_symbols"))
        for (auto* sym : lib->find_all("symbol")) symbols.emplace(sym->atom_at(1), sym);

    static const std::set<std::string> metadata{
        "version", "generator", "generator_version", "uuid", "paper", "title_block", "lib_symbols",
        "sheet_instances", "symbol_instances", "embedded_fonts", "embedded_files", "bus_alias", "setup"};
    for (const auto& n : root.items) {
        const auto& k = n.head();
        if (!n.is_list || metadata.contains(k)) continue;
        try {
            if (k == "symbol") symbol(sheet, n, symbols, project, contacts);
            else if (k == "wire") graphic(sheet, n, Ink::Wire);
            else if (k == "junction") graphic(sheet, n, Ink::Junction);
            else if (k == "bus" || k == "bus_entry") graphic(sheet, n, Ink::Bus);
            else if (k == "hierarchical_label") port(sheet, n, false);
            else if (k == "label" || k == "global_label" || k == "netclass_flag") {
                text(sheet, n, k == "label" ? Ink::Wire : Ink::Label, n.atom_at(1));
                for (auto* p : n.find_all("property")) text(sheet, *p, Ink::Label, p->atom_at(2));
            } else if (k == "sheet") {
                graphic(sheet, n, Ink::Sheet);
                for (auto* p : n.find_all("property")) {
                    auto value = p->atom_at(2);
                    if (p->atom_at(1) == "Sheetfile") value = "File: " + value;
                    text(sheet, *p, Ink::Sheet, value);
                }
                for (auto* p : n.find_all("pin")) {
                    const auto pos = xy(child(*p, "at"));
                    const auto end = port(sheet, *p, true);
                    sheet.pins.push_back({pos, end, property(n, "Sheetname"), uuid_key(field(n, "uuid")),
                                          p->atom_at(1), p->atom_at(1), 0});
                }
            } else graphic(sheet, n, Ink::Note);
        } catch (const std::exception& e) {
            warn(sheet, k + " at line " + std::to_string(n.line) + ": " + e.what());
        }
    }
}

std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

struct Hierarchy {
    std::vector<Sheet> sheets;
    std::set<fs::path> ancestors;
    std::string project;

    const std::map<std::string, std::string>* memory = nullptr;

    void load(const fs::path& file, std::size_t index) {
        if (ancestors.size() >= 64) throw std::runtime_error("Sheet depth exceeds 64.");
        if (!memory && (file.extension() != ".kicad_sch" || !fs::is_regular_file(file)))
            throw std::runtime_error("Missing or invalid schematic: " + utf8(file.filename()));
        const auto real = memory ? file.lexically_normal() : fs::canonical(file);
        if (ancestors.contains(real)) throw std::runtime_error("Recursive sheet: " + utf8(file.filename()));
        std::string bytes;
        if (!memory) {
            std::ifstream in(file, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open " + utf8(file.filename()));
            bytes.resize(fs::file_size(file));
            if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
                throw std::runtime_error("Cannot read " + utf8(file.filename()));
        }
        const auto root = parse_kicad_sexpr(memory ? memory->at(gui_generic_path(real)) : bytes);
        if (root.head() != "kicad_sch") throw std::runtime_error("Expected a KiCad schematic.");
        if (!index) {
            const auto id = uuid_key(field(root, "uuid"));
            if (id.empty() || id.find('/') != std::string::npos)
                throw std::runtime_error("Missing or invalid root UUID.");
            sheets[0].path = "/" + id;
        }
        sheets[index].file = real;
        scene(sheets[index], root, project);

        ancestors.insert(real);
        std::set<std::string> ids;
        for (auto* n : root.find_all("sheet")) {
            if (sheets.size() >= 4096) {
                warn(sheets[index], "The tree exceeds 4096 instances.");
                break;
            }
            std::size_t target = index;
            try {
                const auto id = uuid_key(field(*n, "uuid"));
                if (id.empty() || id.find('/') != std::string::npos || !ids.insert(id).second)
                    throw std::runtime_error("Invalid or duplicate sheet UUID.");
                auto name = property(*n, "Sheetname");
                auto filename = property(*n, "Sheetfile");
                std::replace(filename.begin(), filename.end(), '\\', '/');
                Sheet sub;
                sub.parent = index;
                sub.name = name.empty() ? filename : name;
                sub.path = sheets[index].path + "/" + id;
                sheets.push_back(std::move(sub));
                target = sheets.size() - 1;
                load(file.parent_path() / fs::path(std::u8string(filename.begin(), filename.end())), target);
            } catch (const std::exception& e) {
                warn(sheets[target], e.what());
            }
        }
        ancestors.erase(real);
    }
};
}  // namespace

Sheet resolve_sheet(const KiCadSExpr& root, const std::string& project) {
    Sheet sheet;
    sheet.path = "/" + uuid_key(field(root, "uuid"));
    scene(sheet, root, project, true);
    return sheet;
}

void Viewer::open(const fs::path& file) {
    Hierarchy tree;
    tree.project = utf8(file.stem());
    tree.sheets.emplace_back().name = tree.project;
    tree.load(file, 0);
    replace(file, std::move(tree.sheets));
}

void Viewer::open_memory(const std::string& root, const std::map<std::string, std::string>& files) {
    Hierarchy tree;
    tree.memory = &files;
    tree.project = utf8(gui_path(root).stem());
    tree.sheets.emplace_back().name = tree.project;
    tree.load(gui_path(root), 0);
    // Save As can change the root name without changing any instance UUID.
    if (!sheets_.empty() && sheets_.front().path == tree.sheets.front().path) file_ = gui_path(root);
    replace(gui_path(root), std::move(tree.sheets));
}

void Viewer::replace(const fs::path& file, std::vector<Sheet> sheets) {
    std::size_t next = 0;
    if (file == file_ && !sheets_.empty()) {
        std::map<std::string, Camera> saved;
        for (const auto& s : sheets_) saved.emplace(s.path, s.camera);
        for (std::size_t i = 0; i < sheets.size(); ++i) {
            auto& s = sheets[i];
            if (const auto it = saved.find(s.path); it != saved.end()) s.camera = it->second;
            if (s.path == current().path) next = i;
        }
        if (sheets[next].path != current().path)
            warn(sheets[0], "The previous instance is missing. The view shows the root.");
    }
    file_ = file;
    sheets_ = std::move(sheets);
    visit(next);
}

void Viewer::visit(std::size_t index) {
    if (index >= sheets_.size()) throw std::out_of_range("Unknown sheet instance");
    index_ = index;
    selected_.reset();
}

const Pin* Viewer::selected() const {
    return selected_ ? &sheets_[index_].pins[*selected_] : nullptr;
}

void Camera::zoom(Point cursor, double factor) {
    const auto next = std::clamp(scale * factor, 0.001, 1000.0);
    center = center + cursor * (1 / scale - 1 / next);
    scale = next;
}

void Sheet::fit(Point viewport) {
    Point lo{1e9, 1e9}, hi{-1e9, -1e9};
    auto add = [&](Point p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    };
    for (const auto& s : strokes) {
        for (auto p : s.points) {
            const Point d{s.radius, s.radius};
            add(p - d);
            add(p + d);
        }
    }
    for (const auto& t : texts) {
        const auto w = t.height * static_cast<double>(t.value.size());
        auto extent = [&](double x, double y) {
            add(t.at + (t.vertical ? Point{y, -x} : Point{x, y}));
        };
        extent(-w * t.align_x, -t.height * t.align_y);
        extent(w * (1 - t.align_x), t.height * (1 - t.align_y));
    }
    camera.center = (lo + hi) * 0.5;
    camera.scale = 0.92 * std::min(viewport.x / std::max(10.0, hi.x - lo.x),
                                   viewport.y / std::max(10.0, hi.y - lo.y));
}

std::vector<std::size_t> Sheet::hits(Point cursor, double tolerance) const {
    std::vector<std::size_t> result;
    double nearest = tolerance;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        const auto a = camera.project(pins[i].contact);
        const auto d = camera.project(pins[i].body) - a;
        const auto q = cursor - a;
        const double dd = d.x * d.x + d.y * d.y;
        const double t = dd > 0 ? std::clamp((q.x * d.x + q.y * d.y) / dd, 0.0, 1.0) : 0;
        const auto distance = length(q - d * t);
        if (distance > nearest + 1e-6) continue;
        if (distance < nearest - 1e-6) result.clear();
        nearest = distance;
        result.push_back(i);
    }
    return result;
}

void Viewer::pick(Point cursor, double tolerance) {
    const auto hits = current().hits(cursor, tolerance);
    const auto last = std::find(hits.begin(), hits.end(), selected_);
    selected_.reset();
    if (!hits.empty()) selected_ = last == hits.end() || last + 1 == hits.end() ? hits.front() : *(last + 1);
}

}  // namespace kr::schematic
