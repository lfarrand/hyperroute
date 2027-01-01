// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/ai_schematic_copilot.hpp"
#include "gui_runner.hpp"

#include "file_set.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Point = schematic::Point;
using Tool = GuiSchematicEditor::Tool;
using Kind = GuiSchematicEditor::Kind;
using Object = GuiSchematicEditor::Object;
using Node = KiCadSExpr;

std::string read_sheet(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open " + gui_path_text(file));
    std::string result(fs::file_size(file), '\0');
    if (!stream.read(result.data(), static_cast<std::streamsize>(result.size())))
        throw std::runtime_error("Cannot read " + gui_path_text(file));
    return result;
}

std::string field(const Node& n, std::string_view key, std::string fallback = {}) {
    const auto* child = n.find(key);
    return child && child->size() > 1 ? child->atom_at(1) : fallback;
}

std::string property(const Node& n, std::string_view key) {
    for (const auto* p : n.find_all("property"))
        if (p->atom_at(1) == key) return p->atom_at(2);
    return {};
}

Point xy(const Node& n) { return {n.number_at(1), n.number_at(2)}; }
double length(Point p) { return std::hypot(p.x, p.y); }
bool same(Point a, Point b) { return length(a - b) < 1e-6; }

bool same_path(std::string_view a, std::string_view b) {
    auto lower = [](char c) { return c >= 'A' && c <= 'F' ? c - 'A' + 'a' : static_cast<int>(c); };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

Point project(Point p, Point a, Point b) {
    const auto d = b - a, v = p - a;
    const auto n = d.x * d.x + d.y * d.y;
    return n == 0 ? a : a + d * std::clamp((d.x * v.x + d.y * v.y) / n, 0.0, 1.0);
}

std::string next_name(std::string name) {
    auto i = name.find_last_not_of("0123456789") + 1;
    if (i == name.size()) return name;
    for (auto j = name.size(); j > i; --j) {
        if (name[j - 1] != '9') {
            ++name[j - 1];
            return name;
        }
        name[j - 1] = '0';
    }
    name.insert(i, 1, '1');
    return name;
}

void reflect(std::string& mirror, double& angle, char axis) {
    if (axis != 'x' && axis != 'y') throw std::invalid_argument("Invalid mirror axis.");
    if (mirror.empty()) mirror = axis;
    else {
        if (mirror.front() != axis) angle = std::fmod(angle + 180, 360);
        mirror.clear();
    }
}

SchematicCommand make_label(const Object& o) {
    if (o.value.empty()) throw std::invalid_argument("Enter a net name.");
    const auto p = o.a;
    if (o.label == Tool::Global)
        return SchematicGlobalLabel{o.value, "bidirectional", p.x, p.y, o.angle, 1.27, "left", o.id};
    if (o.label == Tool::Hierarchical)
        return SchematicHierarchicalLabel{o.value, "bidirectional", p.x, p.y, o.angle, 1.27, "left", o.id};
    return SchematicLabel{o.value, p.x, p.y, o.angle, 1.27, "left bottom", o.id};
}

SchematicCommand segment(const Object& o) {
    if (same(o.a, o.b)) throw std::invalid_argument("A segment needs two different endpoints.");
    if (o.kind == Kind::Wire) return SchematicWire{o.a.x, o.a.y, o.b.x, o.b.y, o.width, o.style, o.id};
    return SchematicBus{o.a.x, o.a.y, o.b.x, o.b.y, o.width, o.style, o.id};
}

}  // namespace

GuiSchematicEditor::GuiSchematicEditor() { new_schematic(); }

void GuiSchematicEditor::require_write() const {
    inspect::require_write(project_);
    inspect::require_write(path_);
}

void GuiSchematicEditor::new_schematic() {
    require_write();
    SchematicProjectSpec spec;
    spec.project_name = "Untitled";
    spec.root_sheet.file_name = "Untitled.kicad_sch";
    const auto blank = generate_schematic_project(spec).front();
    path_.clear();
    register_symbol_library = false;
    label = "NET1";
    root_ = blank.relative_path;
    saved_ = {{root_, blank.content}};
    doc_.emplace(root_, saved_);
    viewer_ = {};
    pending_.reset();
    activate(Tool::Select);
    refresh();
}

void GuiSchematicEditor::open(const fs::path& path) {
    const auto full = fs::absolute(path).lexically_normal();
    const auto root = gui_path_text(full.filename());
    SchematicEditor::Files files;
    bool uses_companion = false;
    auto load = [&](auto&& self, const fs::path& file, int depth) -> void {
        const auto name = gui_generic_path(file);
        if (files.contains(name)) return;
        if (file.has_root_path() || file.empty() || *file.begin() == ".." ||
            file.extension() != ".kicad_sch" || files.size() >= 4096 || depth >= 64)
            throw std::invalid_argument("Invalid schematic path: " + name);
        const auto parsed = parse_kicad_sexpr(files[name] = read_sheet(full.parent_path() / file));
        if (const auto* libs = parsed.find("lib_symbols")) {
            for (const auto* entry : libs->find_all("symbol"))
                if (entry->atom_at(1).starts_with("HyperRoute:")) uses_companion = true;
        }
        for (const auto* child : parsed.find_all("sheet"))
            self(self, (file.parent_path() / gui_path(property(*child, "Sheetfile"))).lexically_normal(), depth + 1);
    };
    load(load, full.filename(), 0);
    const auto settings = fs::path(full).replace_extension(".kicad_pro");
    GuiSchematicEditor next;
    next.doc_.emplace(root, files, fs::exists(settings) ? read_sheet(settings) : "");
    next.saved_ = std::move(files);
    next.path_ = full;
    next.project_ = project_;
    const auto library = full.parent_path() / "HyperRoute.kicad_sym";
    next.register_symbol_library = uses_companion && fs::is_regular_file(full.parent_path() / "sym-lib-table") &&
        fs::is_regular_file(library) && fs::file_size(library) == companion_symbol_library().size() &&
        read_sheet(library) == companion_symbol_library();
    next.root_ = root;
    next.grid_ = grid_;
    next.imported_ = imported_;
    next.refresh();
    *this = std::move(next);
}

void GuiSchematicEditor::save() {
    require_write();
    if (path_.empty()) throw std::invalid_argument("Choose a schematic file first.");
    save_as(path_);
}

void GuiSchematicEditor::save_as(const fs::path& path) {
    require_write();
    inspect::require_write(path);
    if (pending_) throw std::logic_error("Sheet confirmation pending.");
    if (path.extension() != ".kicad_sch") throw std::invalid_argument("Save as a .kicad_sch file.");
    const auto full = fs::absolute(path).lexically_normal();
    const auto name_on_disk = gui_path_text(full.filename());
    std::optional<SchematicEditor> candidate;
    if (name_on_disk != root_ || register_symbol_library) {
        candidate = *doc_;
        candidate->rename_root(name_on_disk);
        if (register_symbol_library) candidate->use_companion_library();
    }
    const auto& files = candidate ? candidate->files() : doc_->files();
    std::vector<detail::FileUpdate> writes;
    for (const auto& [name, bytes] : files) {
        const bool root = name == name_on_disk;
        const auto target = root ? full : full.parent_path() / gui_path(name);
        inspect::require_write(target);
        if (!root && (target == full || (fs::exists(full) && fs::exists(target) &&
                                        fs::equivalent(target, full))))
            throw std::invalid_argument("The root would overwrite a child sheet.");
        const auto original = root ? path_ : path_.parent_path() / gui_path(name);
        detail::FileUpdate update(target);
        if (!path_.empty() && target == original) {
            if (update.original != saved_.at(root ? root_ : name))
                throw std::runtime_error("File changed on disk. Reload or save elsewhere: " + name);
        } else if (!root && update.original && update.original != bytes) {
            throw std::runtime_error("Refusing to overwrite another project's sheet: " + name);
        }
        if (update.original == bytes) continue;
        update.candidate = &bytes;
        writes.push_back(std::move(update));
    }
    // Stage the whole set and retain backups until the last sheet has been replaced.
    if (register_symbol_library) {
        detail::publish_with_symbol_library(full, std::move(writes));
    } else {
        for (const auto& update : writes) fs::create_directories(update.path.parent_path());
        detail::publish_files(writes, {});
    }
    path_ = full;
    if (candidate) {
        doc_ = std::move(candidate);
        root_ = name_on_disk;
        saved_ = doc_->files();
        refresh();
    } else {
        saved_ = doc_->files();
        dirty_ = false;
    }
}

const ExtractedSchematicNetlist& GuiSchematicEditor::netlist() const {
    if (!nets_) nets_ = extract_schematic_netlist_memory(root_, doc_->files());
    return *nets_;
}

std::optional<BoardSyncReport> GuiSchematicEditor::preview_sync() const {
    const auto board = fs::path(path_).replace_extension(".kicad_pcb");
    if (path_.empty() || !fs::exists(board)) return {};
    return sync_schematic_to_pcb(netlist(), read_kicad_pcb(read_sheet(board)));
}

void GuiSchematicEditor::run_erc(const std::string& cli) {
    checked_ = false;
    doc_->run_erc(cli, register_symbol_library);
    checked_ = true;
}

void GuiSchematicEditor::jump(std::size_t marker) {
    const auto m = doc_->select(marker);
    const auto& sheets = viewer_.sheets();
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        if (!same_path(sheets[i].path, m.sheet.uuid_path)) continue;
        visit(i);
        sheet().camera = {{m.x_mm, m.y_mm}, 24};
        return;
    }
    throw std::invalid_argument("Marker sheet is unavailable.");
}

std::string GuiSchematicEditor::file() const {
    return gui_generic_path(viewer_.current().file);
}

void GuiSchematicEditor::visit(std::size_t index) {
    viewer_.visit(index);
    activate(Tool::Select);
    index_objects();
}

void GuiSchematicEditor::refresh() {
    dirty_ = saved_ != doc_->files();
    checked_ = false;
    nets_.reset();
    viewer_.open_memory(root_, doc_->files());
    references_.clear();
    library_ = builtin_schematic_symbols();
    for (const auto& [id, part] : imported_) library_[id] = part;
    for (const auto& [name, bytes] : doc_->files()) {
        const auto root = parse_kicad_sexpr(bytes);
        if (const auto* libs = root.find("lib_symbols"))
            for (const auto* n : libs->find_all("symbol"))
                library_[n->atom_at(1)] = read_schematic_library_symbol(*n, bytes);
        for (const auto* n : root.find_all("symbol")) {
            references_.insert(property(*n, "Reference"));
            if (const auto* instances = n->find("instances"))
                for (const auto* project : instances->find_all("project"))
                    for (const auto* path : project->find_all("path")) references_.insert(field(*path, "reference"));
        }
    }
    index_objects();
    if (tool_ == Tool::Component || tool_ == Tool::Power) preview_part();
}

void GuiSchematicEditor::index_objects() {
    objects_.clear();
    const auto& bytes = doc_->files().at(file());
    const auto root = parse_kicad_sexpr(bytes);
    if (const auto* libs = root.find("lib_symbols"))
        for (const auto* n : libs->find_all("symbol"))
            library_[n->atom_at(1)] = read_schematic_library_symbol(*n, bytes);
    for (const auto& n : root.items) {
        if (!n.is_list) continue;
        Object o;
        o.id = field(n, "uuid");
        if (o.id.empty()) continue;
        const auto& k = n.head();
        if (k == "wire" || k == "bus") {
            o.kind = k == "wire" ? Kind::Wire : Kind::Bus;
            const auto* pts = n.find("pts");
            if (!pts) continue;
            const auto ends = pts->find_all("xy");
            if (ends.size() != 2) continue;
            o.a = xy(*ends[0]);
            o.b = xy(*ends[1]);
            if (const auto* stroke = n.find("stroke")) {
                if (const auto* w = stroke->find("width")) o.width = w->number_at(1);
                o.style = field(*stroke, "type", "default");
            }
        } else {
            const auto* at = n.find("at");
            if (!at) continue;
            o.a = o.b = xy(*at);
            if (at->size() > 3) o.angle = at->number_at(3);
            if (k == "symbol") {
                o.library = field(n, "lib_id");
                o.reference = property(n, "Reference");
                if (const auto* inst = n.find("instances"))
                    for (const auto* project : inst->find_all("project"))
                        for (const auto* path : project->find_all("path"))
                            if (same_path(path->atom_at(1), sheet().path)) o.reference = field(*path, "reference");
                o.value = property(n, "Value");
                o.footprint = property(n, "Footprint");
                o.datasheet = property(n, "Datasheet");
                o.mpn = property(n, "MPN");
                o.mirror = field(n, "mirror");
            } else if (k == "label" || k == "global_label" || k == "hierarchical_label") {
                o.kind = Kind::Label;
                o.label = k == "label" ? Tool::Label : k == "global_label" ? Tool::Global : Tool::Hierarchical;
                o.value = n.atom_at(1);
            } else if (k == "junction") {
                o.kind = Kind::Junction;
                if (const auto* d = n.find("diameter")) o.width = d->number_at(1);
            } else if (k == "no_connect") o.kind = Kind::NoConnect;
            else continue;
        }
        objects_.push_back(std::move(o));
    }
    std::erase_if(selected_, [&](const auto& id) {
        return std::none_of(objects_.begin(), objects_.end(), [&](const auto& o) { return o.id == id; });
    });
}

void GuiSchematicEditor::load_library(const fs::path& file_path) {
    const auto bytes = read_sheet(file_path);
    const auto root = parse_kicad_sexpr(bytes);
    if (root.head() != "kicad_symbol_lib") throw std::invalid_argument("Expected a symbol library.");
    std::map<std::string, const Node*> entries;
    for (const auto* n : root.find_all("symbol"))
        if (!entries.emplace(n->atom_at(1), n).second) throw std::invalid_argument("Duplicate symbol.");
    if (entries.empty()) throw std::invalid_argument("Empty library.");
    std::map<std::string, SchematicLibSymbol> parts;
    for (const auto& [name, node] : entries) {
        const auto id = name.find(':') != std::string::npos ? name : gui_path_text(file_path.stem()) + ":" + name;
        // Walk aliases from derived to base. Keep the first override of each field,
        // along with all original drawing primitives and unit definitions.
        std::string source = "(symbol " + quote_kicad_string(id);
        std::set<std::string> seen, fields;
        for (auto* part = node; part;) {
            if (!seen.insert(part->atom_at(1)).second) throw std::invalid_argument("Circular symbol inheritance.");
            for (const auto& item : part->items) {
                if (!item.is_list || item.head() == "extends") continue;
                if (item.head() == "property" && !fields.insert(item.atom_at(1)).second) continue;
                auto text = bytes.substr(item.byte_start, item.byte_end - item.byte_start);
                if (item.head() == "symbol" && part != node) {
                    const auto& body = item.items.at(1);
                    text.replace(body.byte_start - item.byte_start, body.byte_end - body.byte_start,
                                 quote_kicad_string(name + body.atom.substr(part->atom_at(1).size())));
                }
                source += "\n" + text;
            }
            const auto base = field(*part, "extends");
            if (!base.empty() && !entries.contains(base)) throw std::invalid_argument("Missing symbol " + base);
            part = base.empty() ? nullptr : entries.at(base);
        }
        source += ")";
        parts[id] = read_schematic_library_symbol(parse_kicad_sexpr(source), source);
    }
    for (auto& [id, part] : parts) {
        imported_[id] = part;
        library_[id] = std::move(part);
    }
    index_objects();
}

void GuiSchematicEditor::choose(const std::string& id) {
    const auto power = library_.at(id).is_power;
    part_ = id;
    activate(power ? Tool::Power : Tool::Component);
}

void GuiSchematicEditor::activate(Tool tool) {
    quick_part_.reset();
    tool_ = tool;
    selected_.clear();
    start_.reset();
    angle_ = 0;
    mirror_.clear();
    if (tool == Tool::Component || tool == Tool::Power) {
        if (!library_.contains(part_) || library_.at(part_).is_power != (tool == Tool::Power))
            part_ = tool == Tool::Power ? "power:GND" : "Device:R";
        preview_part();
    }
}

void GuiSchematicEditor::choose_quick_part(SchematicSymbol part) {
    choose(part.lib_id);
    quick_part_ = std::move(part);
    preview_part();
}

SchematicSymbol GuiSchematicEditor::symbol(Point p) const {
    const auto& part = library_.at(part_);
    SchematicSymbol s;
    s.lib_id = part.lib_id;
    s.value = part.default_value;
    s.footprint = part.default_footprint;
    if (quick_part_) {
        s.value = quick_part_->value;
        s.footprint = quick_part_->footprint;
        s.extra_properties = quick_part_->extra_properties;
    }
    s.description = part.description;
    s.in_bom = part.in_bom;
    s.on_board = part.on_board;
    s.exclude_from_sim = part.exclude_from_sim;
    s.x_mm = p.x;
    s.y_mm = p.y;
    s.angle_deg = angle_;
    s.mirror = mirror_;
    auto prefix = part.ref_prefix;
    if (prefix.ends_with('?')) prefix.pop_back();
    if (prefix.empty()) prefix = "U";
    auto ref = prefix + (prefix.starts_with('#') ? "01" : "1");
    const auto impact = doc_->preview(file());
    for (const auto& instance : impact.instances) {
        while (references_.contains(ref)) ref = next_name(ref);
        if (same_path(instance.uuid_path, viewer_.current().path)) s.reference = ref;
        if (impact.instances.size() > 1) s.instance_references.emplace(instance.uuid_path, ref);
        ref = next_name(ref);
    }
    return s;
}

void GuiSchematicEditor::preview_part() {
    SchematicProjectSpec spec;
    spec.root_sheet.lib_symbols.push_back(library_.at(part_));
    auto s = symbol({});
    s.instance_references.clear();
    spec.root_sheet.symbols.push_back(s);
    const auto bytes = generate_schematic_project(spec).front().content;
    ghost_ = schematic::resolve_sheet(parse_kicad_sexpr(bytes), spec.project_name);
}

void GuiSchematicEditor::set_grid(double mm) {
    if (mm != 2.54 && mm != 1.27 && mm != 0.635 && mm != 0.254)
        throw std::invalid_argument("Unsupported snap grid.");
    grid_ = mm;
}

GuiSchematicEditor::Snap GuiSchematicEditor::snap_target(Point p, double radius) const {
    const Point grid{std::round(p.x / grid_) * grid_, std::round(p.y / grid_) * grid_};
    Snap result{grid};
    double best = radius;
    const auto consider = [&](Point at, Contact type, const std::string& name) {
        const auto d = length(p - at);
        if (d <= radius && (result.contact == Contact::Grid || d < best - 1e-8)) {
            best = d;
            result = {at, type, name};
        }
    };
    for (const auto& pin : viewer_.current().pins)
        if (length(pin.contact - p) <= radius)
            consider(pin.contact, Contact::Pin, "Pin " + pin.reference + "." + pin.number);
    for (const auto& o : objects_) {
        if (!o.segment()) continue;
        const bool bus = o.kind == Kind::Bus;
        const auto type = bus ? Contact::Bus : Contact::Wire;
        consider(o.a, type, bus ? "Bus" : "Wire");
        consider(o.b, type, bus ? "Bus" : "Wire");
    }
    if (result.contact == Contact::Grid) {
        for (const auto& o : objects_) {
            if (!o.segment()) continue;
            const auto d = length(project(p, o.a, o.b) - p);
            if (d > radius || (result.contact != Contact::Grid && d >= best)) continue;
            best = d;
            const bool bus = o.kind == Kind::Bus;
            result = {project(grid, o.a, o.b), bus ? Contact::Bus : Contact::Wire, bus ? "Bus" : "Wire"};
        }
    }
    return result;
}

std::vector<Point> GuiSchematicEditor::route(Point end) const {
    if (!start_) return {};
    const auto a = *start_, d = end - a;
    if (same(a, end)) return {a};
    Point bend = vertical_ ? Point{a.x, end.y} : Point{end.x, a.y};
    if (diagonal) {
        const double leg = std::min(std::abs(d.x), std::abs(d.y));
        const Point offset{std::copysign(leg, d.x), std::copysign(leg, d.y)};
        bend = vertical_ ? a + offset : end - offset;
    }
    if (same(a, bend) || same(end, bend)) return {a, end};
    return {a, bend, end};
}

void GuiSchematicEditor::click(Point p, double radius) {
    if (pending_) throw std::logic_error("Confirm or cancel the sheet edit first.");
    if (tool_ == Tool::Select) {
        const auto* o = hit(p, radius);
        if (!o || !selected_.contains(o->id)) selected_.clear();
        if (o) selected_.insert(o->id);
        return;
    }
    const auto q = snap_target(p, radius).at;
    Commands commands;
    if (tool_ == Tool::Component || tool_ == Tool::Power) {
        commands.emplace_back(library_.at(part_));
        commands.emplace_back(symbol(q));
    } else if (tool_ == Tool::Wire || tool_ == Tool::Bus) {
        if (!start_) {
            start_ = q;
            return;
        }
        const auto points = route(q);
        if (points.size() < 2) return;
        for (std::size_t i = 1; i < points.size(); ++i) {
            Object line;
            line.kind = tool_ == Tool::Bus ? Kind::Bus : Kind::Wire;
            line.a = points[i - 1];
            line.b = points[i];
            commands.push_back(segment(line));
        }
        if (tool_ == Tool::Wire) {
            for (const auto at : {*start_, q}) {
                bool inside = false, dot = false;
                for (const auto& o : objects_) {
                    if (o.kind == Kind::Junction && same(o.a, at)) dot = true;
                    if (o.kind == Kind::Wire && !same(o.a, at) && !same(o.b, at) &&
                        same(project(at, o.a, o.b), at)) inside = true;
                }
                if (inside && !dot) commands.emplace_back(AddJunction{{at.x, at.y, 0, {}}});
            }
        }
    } else if (tool_ == Tool::Junction) commands.emplace_back(AddJunction{{q.x, q.y, 0, {}}});
    else if (tool_ == Tool::NoConnect) commands.emplace_back(SchematicNoConnect{q.x, q.y, {}});
    else {
        Object o;
        o.a = q;
        o.value = label;
        o.label = tool_;
        o.angle = angle_;
        submit({make_label(o)}, increment ? next_name(label) : label);
        return;
    }
    submit(std::move(commands));
}

const Object* GuiSchematicEditor::hit(Point p, double radius) const {
    const Object* result = nullptr;
    double best = radius;
    const auto& current = viewer_.current();
    // Resolve strokes once per pointer position, even on sheets with thousands of pins.
    std::map<std::string_view, double> body_distance;
    for (const auto& stroke : current.strokes) {
        if (stroke.ink != schematic::Ink::Symbol || stroke.points.empty()) continue;
        const auto id = std::string_view(stroke.id).substr(0, stroke.id.find('/'));
        double distance = std::abs(length(p - stroke.points.front()) - stroke.radius);
        for (std::size_t i = 1; i < stroke.points.size(); ++i)
            distance = std::min(distance, length(p - project(p, stroke.points[i - 1], stroke.points[i])));
        if (distance > radius) continue;
        const auto it = body_distance.try_emplace(id, distance).first;
        it->second = std::min(it->second, distance);
    }
    for (const auto& o : objects_) {
        double d = length(p - o.a);
        if (o.segment()) d = length(p - project(p, o.a, o.b));
        if (o.kind == Kind::Symbol) {
            d = std::max(0.0, d - 1.27);
            if (const auto it = body_distance.find(o.id); it != body_distance.end()) d = std::min(d, it->second);
        } else if (o.kind == Kind::Label) {
            const double span = static_cast<double>(o.value.size()) * 0.85;
            const double rad = o.angle * (3.141592653589793 / 180);
            d = std::max(0.0, length(p - project(p, o.a, o.a + Point{std::cos(rad), -std::sin(rad)} * span)) - 0.7);
        }
        // A label's text can cross a symbol body. Prefer the nearest anchor for
        // overlapping hits, with point objects ahead of segments at a contact.
        const bool closer = !result || (result->segment() && !o.segment()) ||
                            (result->segment() == o.segment() && length(p - o.a) < length(p - result->a));
        if (d < best || (d == best && closer)) {
            best = d;
            result = &o;
        }
    }
    return result;
}

std::string GuiSchematicEditor::datasheet_part() const {
    const auto* symbol = selected();
    if (!symbol || symbol->kind != Kind::Symbol) return {};
    return symbol->mpn.empty() ? symbol->value : symbol->mpn;
}

const Object* GuiSchematicEditor::selected() const {
    if (selected_.size() == 1)
        for (const auto& o : objects_) if (selected_.contains(o.id)) return &o;
    return nullptr;
}

void GuiSchematicEditor::select_box(Point a, Point b) {
    selected_.clear();
    const auto inside = [&](Point p) {
        return p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
               p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
    };
    for (const auto& o : objects_) if (inside(o.a) && inside(o.b)) selected_.insert(o.id);
}

void GuiSchematicEditor::change(Commands& commands, const Object& before, const Object& o) const {
    if (before.id != o.id || before.kind != o.kind) throw std::invalid_argument("Selection changed.");
    if (!std::isfinite(o.a.x) || !std::isfinite(o.a.y) || !std::isfinite(o.b.x) ||
        !std::isfinite(o.b.y) || !std::isfinite(o.width) || o.width < 0 || std::fmod(o.angle, 90) != 0)
        throw std::invalid_argument("Invalid coordinates, width or orientation.");
    if (o.kind == Kind::Symbol) {
        SchematicSymbolUpdate u;
        u.target_uuid = o.id;
        if (o.reference != before.reference) {
            if (o.reference.empty() || references_.contains(o.reference))
                throw std::invalid_argument("Enter an unused reference.");
            u.reference = o.reference;
            u.reference_path = viewer_.current().path;
        }
        if (o.value != before.value) u.value = o.value;
        if (o.footprint != before.footprint) u.footprint = o.footprint;
        if (o.datasheet != before.datasheet) u.datasheet = o.datasheet;
        if (o.mirror != before.mirror) u.mirror = o.mirror;
        if (!same(o.a, before.a)) {
            u.x_mm = o.a.x;
            u.y_mm = o.a.y;
        }
        if (o.angle != before.angle) u.angle_deg = o.angle;
        commands.emplace_back(u);
    } else if (o.kind == Kind::Label && before.label == o.label) {
        if (o.value.empty()) throw std::invalid_argument("Enter a net name.");
        SchematicLabelUpdate u;
        u.target_uuid = o.id;
        u.kind.clear();
        u.text = o.value;
        u.x_mm = o.a.x;
        u.y_mm = o.a.y;
        u.angle_deg = o.angle;
        commands.emplace_back(u);
    } else {
        commands.emplace_back(RemoveSchematicObject{o.kind, o.id});
        if (o.segment()) commands.push_back(segment(o));
        else if (o.kind == Kind::Label) commands.push_back(make_label(o));
        else if (o.kind == Kind::Junction) commands.emplace_back(AddJunction{{o.a.x, o.a.y, o.width, o.id}});
        else commands.emplace_back(SchematicNoConnect{o.a.x, o.a.y, o.id});
    }
}

void GuiSchematicEditor::edit(const Object& replacement) {
    if (!selected()) throw std::invalid_argument("Select one object first.");
    Commands commands;
    change(commands, *selected(), replacement);
    submit(std::move(commands));
}

void GuiSchematicEditor::move(Point delta) {
    delta = {std::round(delta.x / grid_) * grid_, std::round(delta.y / grid_) * grid_};
    if (same(delta, {})) return;
    Commands commands;
    std::vector<Point> contacts;
    for (const auto& pin : sheet().pins)
        if (selected_.contains(pin.symbol_id)) contacts.push_back(pin.contact);
    const auto attached = [&](Point p) {
        return std::any_of(contacts.begin(), contacts.end(), [&](Point q) { return same(q, p); });
    };
    for (const auto& o : objects_) {
        auto next = o;
        const bool chosen = selected_.contains(o.id);
        if (chosen || (o.kind == Kind::NoConnect && attached(o.a))) {
            next.a = o.a + delta;
            next.b = o.b + delta;
        } else if (o.kind == Kind::Wire && (attached(o.a) || attached(o.b))) {
            const bool first = attached(o.a);
            if (first) next.a = o.a + delta;
            if (attached(o.b)) next.b = o.b + delta;
            if (same(next.a, next.b)) {
                commands.emplace_back(RemoveSchematicObject{o.kind, o.id});
                continue;
            }
            if (next.a.x != next.b.x && next.a.y != next.b.y &&
                (o.a.x == o.b.x || o.a.y == o.b.y)) {
                auto stub = next;
                stub.id.clear();
                const Point fixed = first ? next.b : next.a, moving = first ? next.a : next.b;
                const Point bend = o.a.x == o.b.x ? Point{fixed.x, moving.y} : Point{moving.x, fixed.y};
                stub.a = moving;
                stub.b = bend;
                commands.push_back(segment(stub));
                next.a = bend;
                next.b = fixed;
            }
        } else continue;
        change(commands, o, next);
    }
    submit(std::move(commands));
}

void GuiSchematicEditor::rotate() {
    if (tool_ != Tool::Select) {
        angle_ = std::fmod(angle_ + 90, 360);
        if (tool_ == Tool::Component || tool_ == Tool::Power) preview_part();
        return;
    }
    Commands commands;
    for (const auto& o : objects_) {
        if (!selected_.contains(o.id)) continue;
        auto next = o;
        if (o.segment()) next.b = o.a + Point{o.b.y - o.a.y, o.a.x - o.b.x};
        else if (o.kind == Kind::Symbol || o.kind == Kind::Label)
            next.angle = std::fmod(o.angle + 90, 360);
        else continue;
        change(commands, o, next);
    }
    submit(std::move(commands));
}

void GuiSchematicEditor::mirror(char axis) {
    if (tool_ == Tool::Component || tool_ == Tool::Power) {
        reflect(mirror_, angle_, axis);
        preview_part();
        return;
    }
    Commands commands;
    for (const auto& o : objects_) {
        if (!selected_.contains(o.id)) continue;
        auto next = o;
        if (o.kind == Kind::Symbol) reflect(next.mirror, next.angle, axis);
        else if (o.segment()) {
            if (axis == 'x') next.b.y = 2 * o.a.y - o.b.y;
            else next.b.x = 2 * o.a.x - o.b.x;
        } else if (o.kind == Kind::Label) next.angle = std::fmod((axis == 'x' ? 360 : 540) - o.angle, 360);
        else continue;
        change(commands, o, next);
    }
    submit(std::move(commands));
}

void GuiSchematicEditor::erase() {
    Commands commands;
    for (const auto& o : objects_)
        if (selected_.contains(o.id)) commands.emplace_back(RemoveSchematicObject{o.kind, o.id});
    submit(std::move(commands));
}

void GuiSchematicEditor::submit(Commands commands, std::string next_label) {
    require_write();
    if (commands.empty()) return;
    if (pending_) throw std::logic_error("Sheet confirmation pending.");
    gesture_ = {file(), std::move(commands)};
    next_label_ = std::move(next_label);
    execute(Action::Apply, doc_->preview(gesture_.file));
}

std::string GuiSchematicEditor::prepare_coach(const SchematicIntent& intent, const SchematicPatchProposal& patch) const {
    auto copy = *doc_;
    if (pending_ || intent.root != root_ || patch.revision != copy.revision() ||
        !apply_schematic_patch(copy, intent, patch)) throw std::invalid_argument("The sheet changed. Check it again.");
    return copy.files().at(root_);
}

void GuiSchematicEditor::replace_root(const std::string& bytes) {
    require_write();
    doc_->replace_root(bytes);
    last_action_ = Action::Coach;
    activate(Tool::Select);
    refresh();
}

void GuiSchematicEditor::undo() { execute(Action::Undo, doc_->preview_undo()); }
void GuiSchematicEditor::redo() { execute(Action::Redo, doc_->preview_redo()); }

void GuiSchematicEditor::confirm(bool accept) {
    auto impact = std::exchange(pending_, {});
    if (accept && impact) execute(action_, impact, true);
}

void GuiSchematicEditor::execute(Action action, const std::optional<SheetImpact>& impact, bool confirmed) {
    require_write();
    if (!impact) return;
    if (pending_) throw std::logic_error("Sheet confirmation pending.");
    if (impact->instances.size() > 1 && !confirmed) {
        pending_ = impact;
        action_ = action;
        return;
    }
    const bool changed = action == Action::Apply ? doc_->apply(gesture_, impact) :
                         action == Action::Undo ? doc_->undo(impact) : doc_->redo(impact);
    if (!changed) return;
    last_action_ = action;
    start_.reset();
    if (action == Action::Apply) {
        if (!next_label_.empty()) label = next_label_;
        if (tool_ == Tool::Component || tool_ == Tool::Power) {
            std::erase(recent_, part_);
            recent_.insert(recent_.begin(), part_);
            if (recent_.size() > 5) recent_.pop_back();
        }
    } else activate(Tool::Select);
    refresh();
}

}  // namespace kr
