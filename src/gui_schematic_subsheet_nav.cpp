// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_schematic_subsheet_nav.hpp"

#include "gui_runner.hpp"
#include "kr/sexpr.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#include "gui_daily_ergonomics_panel.hpp"
#endif

namespace kr::schematic {
namespace {
using Editor = GuiSchematicEditor;
using Node = KiCadSExpr;

void require(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}

const Node& field(const Node& node, std::string_view key) {
    const auto* child = node.find(key);
    require(child != nullptr, "Incomplete sheet geometry or identity.");
    return *child;
}

std::string uuid_of(const Node& node) { return field(node, "uuid").atom_at(1); }

std::string lower(std::string text, char last = 'Z') {
    for (auto& c : text)
        if (c >= 'A' && c <= last) c = static_cast<char>(c + ('a' - 'A'));
    return text;
}

Point xy(const Node& node) { return {node.number_at(1), node.number_at(2)}; }

bool valid_box(Point at, Point size) {
    // Keep both ends representable on the extractor's micrometre grid.
    constexpr double limit = 1e12;
    return std::abs(at.x) <= limit && std::abs(at.y) <= limit && size.x >= 0.001 && size.y >= 0.001 &&
           size.x <= limit && size.y <= limit;
}

const Node& find_block(const Node& root, const std::string& uuid) {
    for (const auto* sheet : root.find_all("sheet"))
        if (uuid_of(*sheet) == uuid) return *sheet;
    throw std::invalid_argument("Unknown sheet block.");
}

SubSheetBlock read_block(const Node& sheet) {
    SubSheetBlock block;
    block.uuid = uuid_of(sheet);
    block.at = xy(field(sheet, "at"));
    block.size = xy(field(sheet, "size"));
    require(valid_box(block.at, block.size), "Invalid sheet bounds.");
    for (const auto* p : sheet.find_all("property")) {
        if (p->atom_at(1) == "Sheetname") block.name = p->atom_at(2);
        if (p->atom_at(1) == "Sheetfile") block.file_name = p->atom_at(2);
    }
    for (const auto* pin : sheet.find_all("pin")) {
        auto& contact = block.pins.emplace_back();
        contact.name = pin->atom_at(1);
        contact.shape = pin->atom_at(2);
        const auto& at = field(*pin, "at");
        contact.x_mm = at.number_at(1);
        contact.y_mm = at.number_at(2);
        if (at.size() > 3) contact.angle_deg = at.number_at(3);
        if (pin->find("uuid")) contact.uuid = uuid_of(*pin);
    }
    return block;
}
}  // namespace

std::vector<Breadcrumb> build_breadcrumbs(const Viewer& viewer) {
    std::vector<Breadcrumb> result;
    const auto& sheets = viewer.sheets();
    if (sheets.empty()) return result;
    auto index = static_cast<std::size_t>(&viewer.current() - sheets.data());
    for (;;) {
        const auto& sheet = sheets.at(index);
        result.push_back({sheet.name, index, gui_generic_path(sheet.file), 0, result.empty()});
        if (!index) break;
        index = sheet.parent;
    }
    std::reverse(result.begin(), result.end());
    for (std::size_t i = 0; i < result.size(); ++i) result[i].depth = i;
    return result;
}

const std::vector<SubSheetBlock>& SubSheetNavigation::blocks(const Editor& editor) {
    const auto& current = editor.viewer().current();
    const auto& text = editor.document().files().at(gui_generic_path(current.file));
    const auto& sheets = editor.viewer().sheets();
    const auto still_mapped = [&](const SubSheetBlock& b) {
        return b.sheet_index < sheets.size() && sheets[b.sheet_index].path == path_ + "/" + lower(b.uuid, 'F');
    };
    if (path_ == current.path && text_ == text && std::all_of(blocks_.begin(), blocks_.end(), still_mapped))
        return blocks_;
    const auto parent = static_cast<std::size_t>(&current - sheets.data());
    std::map<std::string, std::size_t> children;
    for (auto i = parent + 1; i < sheets.size(); ++i)
        if (sheets[i].parent == parent && !sheets[i].file.empty()) children.emplace(sheets[i].path, i);
    std::vector<SubSheetBlock> next;
    const auto root = parse_kicad_sexpr(text);
    for (const auto* node : root.find_all("sheet")) {
        // The viewer tolerates incomplete graphics. Keep other children usable.
        SubSheetBlock block;
        try {
            block = read_block(*node);
        } catch (const ParseError&) {
            continue;
        } catch (const std::invalid_argument&) {
            continue;
        }
        const auto it = children.find(current.path + "/" + lower(block.uuid, 'F'));
        if (it == children.end()) continue;
        block.sheet_index = it->second;
        next.push_back(std::move(block));
    }
    std::sort(next.begin(), next.end(), [](const auto& a, const auto& b) {
        const double x = a.size.x * a.size.y, y = b.size.x * b.size.y;
        return x == y ? a.uuid < b.uuid : x < y;
    });
    path_ = current.path;
    text_ = text;
    blocks_ = std::move(next);
    return blocks_;
}

const SubSheetBlock* SubSheetNavigation::hit_test_sheet_block(Point p, double tolerance) const {
    if (tolerance < 0 || !std::isfinite(tolerance)) return nullptr;
    for (const auto& block : blocks_) {
        const auto end = block.at + block.size;
        if (p.x >= block.at.x - tolerance && p.x <= end.x + tolerance &&
            p.y >= block.at.y - tolerance && p.y <= end.y + tolerance) return &block;
    }
    return nullptr;
}

bool SubSheetNavigation::visit(Editor& editor, std::size_t index) {
    const auto& current = editor.sheet();
    if (editor.pending() || &current == &editor.viewer().sheets().at(index)) return false;
    past_.push_back({current.path, current.camera});
    editor.visit(index);
    future_.clear();
    return true;
}

bool SubSheetNavigation::on_canvas_double_click(Editor& editor, Point p, double tolerance) {
    if (editor.tool() != Editor::Tool::Select) return false;
    blocks(editor);
    const auto* block = hit_test_sheet_block(p, tolerance);
    return block && visit(editor, block->sheet_index);
}

bool SubSheetNavigation::navigate_to_breadcrumb(Editor& editor, std::size_t index) {
    const auto crumbs = build_breadcrumbs(editor.viewer());
    return index < crumbs.size() && visit(editor, crumbs[index].sheet_index);
}

bool SubSheetNavigation::navigate_parent(Editor& editor) {
    return visit(editor, editor.sheet().parent);
}

bool SubSheetNavigation::restore(Editor& editor, std::vector<Location>& from, std::vector<Location>& to) {
    if (editor.pending()) return false;
    const auto& sheets = editor.viewer().sheets();
    while (!from.empty()) {
        const auto& target = from.back();
        const auto it = std::find_if(sheets.begin(), sheets.end(), [&](const Sheet& sheet) {
            return sheet.path == target.path;
        });
        if (it != sheets.end()) {
            to.push_back({editor.sheet().path, editor.sheet().camera});
            editor.visit(static_cast<std::size_t>(it - sheets.begin()));
            editor.sheet().camera = target.camera;
            from.pop_back();
            return true;
        }
        from.pop_back();
    }
    return false;
}

bool SubSheetNavigation::back(Editor& editor) { return restore(editor, past_, future_); }
bool SubSheetNavigation::forward(Editor& editor) { return restore(editor, future_, past_); }

namespace {
SubSheetCommand begin_command(const Editor& editor, const std::string& uuid) {
    require(!editor.pending(), "Resolve the pending edit first.");
    SubSheetCommand command;
    command.root = gui_generic_path(editor.viewer().sheets().front().file);
    command.parent = gui_generic_path(editor.viewer().current().file);
    command.impact = editor.document().preview(command.parent);
    command.before = editor.document().files().at(command.parent);
    command.uuid = uuid;
    return command;
}

std::string child_path(const std::string& parent, const std::string& name) {
    return gui_generic_path((gui_path(parent).parent_path() / gui_path(name)).lexically_normal());
}

void check_name(const std::string& name) {
    require(name.find_first_not_of(" \t") != std::string::npos &&
            std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; }),
            "Enter a nonempty name without control characters.");
}

void check_port(const SheetPort& port) {
    check_name(port.name);
    const auto& s = port.shape;
    require(s == "input" || s == "output" || s == "bidirectional" || s == "tri_state" || s == "passive",
            "Unsupported sheet pin shape.");
}

using Contacts = std::set<std::pair<long long, long long>>;

auto grid(Point p) {
    return std::pair{std::llround(p.x * 1000), std::llround(p.y * 1000)};
}

SchematicSheetPin place_pin(const SheetPort& port, const std::string& uuid, Point at, Point size,
                            Contacts& occupied) {
    SchematicSheetPin pin;
    pin.name = port.name;
    pin.shape = port.shape;
    pin.uuid = deterministic_schematic_uuid(uuid, "pin|" + port.name);
    const bool right = port.shape == "output";
    pin.angle_deg = right ? 0 : 180;
    pin.justify = right ? "right" : "left";
    pin.x_mm = at.x + (right ? size.x : 0);
    for (std::size_t i = 1; ; ++i) {
        const auto offset = 2.54 * i;
        require(offset < size.y, "Increase sheet height for additional pins.");
        pin.y_mm = at.y + offset;
        if (occupied.insert(grid({pin.x_mm, pin.y_mm})).second) return pin;
    }
}

void check_new_file(const Editor& editor, const std::string& name, const std::string& path) {
    check_name(name);
    const auto relative = gui_path(name);
    require(!relative.has_root_path() && relative.extension() == ".kicad_sch" &&
            name.find_first_of("\\:$") == std::string::npos && name.find("//") == std::string::npos,
            "Use a relative schematic filename.");
    for (const auto& part : relative) {
        const auto segment = gui_path_text(part);
        require(!segment.empty() && segment.back() != '.' && segment.back() != ' ',
                "Sheet paths cannot traverse directories or contain ambiguous names.");
    }
    const auto key = lower(path);
    for (const auto& [file, bytes] : editor.document().files())
        require(lower(file) != key, "A sheet cannot reuse an existing file or reference an ancestor.");
    if (!editor.path().empty()) {
        auto target = editor.path().parent_path();
        for (const auto& part : gui_path(path)) {
            target /= part;
            require(!std::filesystem::is_symlink(target), "A child path cannot follow a symbolic link.");
        }
        require(!std::filesystem::exists(target), "The child file already exists.");
    }
}

// Write a path per instance when the active parent itself has multiple uses.
void add_instance_paths(SubSheetCommand& command, std::size_t page) {
    if (command.impact.instances.size() < 2) return;
    const auto root = parse_kicad_sexpr(command.after);
    const auto& block = find_block(root, command.uuid);
    const auto& project = field(field(block, "instances"), "project");
    std::string extra;
    for (std::size_t i = 1; i < command.impact.instances.size(); ++i) {
        extra += "\n\t\t\t\t(path " + quote_kicad_string(command.impact.instances[i].uuid_path) +
                 " (page \"" + std::to_string(page + i) + "\"))";
    }
    command.after.insert(field(project, "path").byte_end, extra);
}
}  // namespace

SchematicEditor::Files SubSheetCommand::apply(const SchematicEditor::Files& files, bool undo) const {
    require(files.contains(parent) && files.at(parent) == (undo ? after : before), "Parent sheet changed.");
    if (source_child)
        require(files.contains(child) && files.at(child) == *source_child, "Child sheet changed.");
    auto next = files;
    if (new_child) {
        if (undo) {
            require(next.contains(child) && next.at(child) == *new_child, "Child has subsequent edits.");
            next.erase(child);
        } else {
            require(next.emplace(child, *new_child).second, "Child file already exists.");
        }
    }
    next.at(parent) = undo ? before : after;
    // Check every instance for cycles and missing files before netlist traversal.
    const SchematicEditor checked(root, next);
    require(checked.preview(parent).instances == impact.instances, "Sheet instances changed.");
    return next;
}

SubSheetCommand create_subsheet_block(const Editor& editor, const NewSubSheet& spec) {
    check_name(spec.name);
    require(spec.name.find('/') == std::string::npos && valid_box(spec.at, spec.size),
            "Invalid sheet name or geometry.");
    auto command = begin_command(editor, {});
    command.child = child_path(command.parent, spec.file_name);
    check_new_file(editor, spec.file_name, command.child);
    for (const auto& instance : command.impact.instances)
        require(std::count(instance.uuid_path.begin(), instance.uuid_path.end(), '/') < 64,
                "Sheet depth exceeds the viewer limit.");
    const auto count = editor.viewer().sheets().size();
    require(count + command.impact.instances.size() <= 4096, "Too many sheet instances.");
    command.uuid = deterministic_schematic_uuid(command.parent, "sheet|" + command.child);
    SchematicProjectSpec project;
    project.project_name = editor.viewer().sheets().front().name;
    project.root_sheet.file_name = command.root;
    auto& child = project.child_sheets.emplace_back();
    child.file_name = command.child;
    SchematicEditSpec edit;
    edit.target_sheet = command.parent;
    auto& block = edit.add_sheets.emplace_back();
    block.sheetname = spec.name;
    block.sheetfile = spec.file_name;
    block.uuid = command.uuid;
    block.x_mm = spec.at.x;
    block.y_mm = spec.at.y;
    block.width_mm = spec.size.x;
    block.height_mm = spec.size.y;
    block.page = std::to_string(count + 1);
    Contacts occupied;
    std::set<std::string> names;
    for (const auto& port : spec.ports) {
        check_port(port);
        require(names.insert(port.name).second, "Duplicate sheet pin name.");
        block.pins.push_back(place_pin(port, block.uuid, spec.at, spec.size, occupied));
        auto& label = child.hierarchical_labels.emplace_back();
        label.text = port.name;
        label.shape = port.shape;
        label.x_mm = 25.4;
        label.y_mm = 25.4 + 2.54 * (names.size() - 1);
    }
    command.new_child = generate_schematic_project(project).at(1).content;
    command.after = apply_schematic_edits(command.before, edit, project.project_name,
                                          command.impact.instances.front().uuid_path).updated_text;
    add_instance_paths(command, count + 1);
    return command;
}

namespace {
// Patch only the atoms we own. Offsets always refer to the original text.
struct Patches {
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> edits;

    void replace(const Node& node, std::string value) {
        edits.emplace(node.byte_start, std::pair{node.byte_end - node.byte_start, std::move(value)});
    }

    void point(const Node& node, Point p) {
        const auto number = [](double v) {
            char buffer[64];
            auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, v, std::chars_format::fixed, 6);
            require(error == std::errc{}, "Coordinate out of range.");
            while (end[-1] == '0') --end;
            if (end[-1] == '.') --end;
            return std::string(buffer, end);
        };
        replace(node.items.at(1), number(p.x));
        replace(node.items.at(2), number(p.y));
    }

    std::string apply(std::string text) const {
        for (const auto& [offset, edit] : edits) text.replace(offset, edit.first, edit.second);
        return text;
    }
};
}  // namespace

SubSheetCommand sync_sheet_pins_with_child(const Editor& editor, const std::string& uuid,
                                          const std::map<std::string, std::string>& renames) {
    auto command = begin_command(editor, uuid);
    const auto root = parse_kicad_sexpr(command.before);
    const auto& sheet = find_block(root, uuid);
    const auto block = read_block(sheet);
    command.child = child_path(command.parent, block.file_name);
    command.source_child = editor.document().files().at(command.child);
    const auto child = parse_kicad_sexpr(*command.source_child);
    std::map<std::string, std::string> labels;
    for (const auto* label : child.find_all("hierarchical_label")) {
        const auto& name = label->atom_at(1);
        const auto shape = label->find("shape") ? field(*label, "shape").atom_at(1) : "bidirectional";
        check_port({name, shape});
        const auto [it, inserted] = labels.emplace(name, shape);
        require(inserted || it->second == shape, "Conflicting directions on the same child label.");
    }

    Patches patches;
    std::set<std::string> seen, ids;
    Contacts occupied;
    std::size_t renamed = 0;
    for (const auto* pin : sheet.find_all("pin")) {
        const auto& old = pin->atom_at(1);
        const auto rename = renames.find(old);
        const auto& name = rename == renames.end() ? old : rename->second;
        require(seen.insert(name).second, "Duplicate parent pin.");
        const auto label = labels.find(name);
        if (rename != renames.end()) {
            require(label != labels.end(), "Rename target is absent from the child.");
            patches.replace(pin->items[1], quote_kicad_string(name));
            ++renamed;
        }
        // Reserve even an orphan's contact for this sync. Its wire must
        // never acquire an unrelated label merely because a slot opened.
        occupied.insert(grid(xy(field(*pin, "at"))));
        if (label == labels.end()) {
            command.orphaned.push_back(name);
            patches.replace(*pin, "");
            continue;
        }
        if (pin->find("uuid")) ids.insert(uuid_of(*pin));
        if (label->second != pin->atom_at(2)) {
            command.changed_shape.push_back(name);
            patches.replace(pin->items[2], label->second);
        }
    }
    require(renamed == renames.size(), "Rename source is absent from the parent.");
    command.after = patches.apply(command.before);
    SchematicEditSpec edit;
    edit.target_sheet = command.parent;
    auto& update = edit.update_sheets.emplace_back();
    update.target_uuid = uuid;
    for (const auto& [name, shape] : labels) {
        if (seen.contains(name)) continue;
        command.missing.push_back(name);
        auto pin = place_pin({name, shape}, uuid, block.at, block.size, occupied);
        // A renamed pin may still own the ID originally derived from this name.
        while (!ids.insert(pin.uuid).second) pin.uuid = deterministic_schematic_uuid(uuid, pin.uuid);
        update.add_pins.push_back(std::move(pin));
    }
    if (!update.add_pins.empty())
        command.after = apply_schematic_edits(command.after, edit).updated_text;
    return command;
}

SubSheetCommand move_resize_subsheet_block(const Editor& editor, const std::string& uuid,
                                          Point at, Point size) {
    require(valid_box(at, size), "Invalid sheet bounds.");
    auto command = begin_command(editor, uuid);
    const auto root = parse_kicad_sexpr(command.before);
    const auto& sheet = find_block(root, uuid);
    const auto block = read_block(sheet);
    command.child = child_path(command.parent, block.file_name);
    command.source_child = editor.document().files().at(command.child);
    Patches patches;
    patches.point(field(sheet, "at"), at);
    patches.point(field(sheet, "size"), size);
    for (const auto* prop : sheet.find_all("property")) {
        if (const auto* pos = prop->find("at")) {
            auto p = xy(*pos) - block.at;
            if (p.y >= block.size.y) p.y += size.y - block.size.y;
            patches.point(*pos, at + p);
        }
    }

    // Keep the offset along the edge where possible. A shrink that would
    // coalesce contacts must be rejected before changing any attached wires.
    std::map<std::pair<long long, long long>, Point> moved;
    Contacts occupied;
    const auto align = [](double value, double extent, double next) {
        if (std::abs(value - extent) < 1e-6) return next;
        return std::clamp(value, 0.0, next);
    };
    for (const auto* pin : sheet.find_all("pin")) {
        const auto& pos = field(*pin, "at");
        const auto old = xy(pos);
        const auto offset = old - block.at;
        const auto p = at + Point{align(offset.x, block.size.x, size.x), align(offset.y, block.size.y, size.y)};
        require(occupied.insert(grid(p)).second, "Resize would short two sheet pins.");
        patches.point(pos, p);
        moved.emplace(grid(old), p);
    }
    for (const auto* wire : root.find_all("wire")) {
        for (const auto* end : field(*wire, "pts").find_all("xy")) {
            const auto it = moved.find(grid(xy(*end)));
            if (it != moved.end()) patches.point(*end, it->second);
        }
    }
    command.after = patches.apply(command.before);
    const auto next = command.apply(editor.document().files());
    const auto netlist = extract_schematic_netlist_memory(command.root, next);
    const auto& original = editor.netlist().nets;
    require(std::equal(original.begin(), original.end(), netlist.nets.begin(), netlist.nets.end(),
                       [](const auto& a, const auto& b) { return a.name == b.name && a.nodes == b.nodes; }),
            "Move would change electrical connectivity.");
    return command;
}

#ifdef KR_HAS_IMGUI
namespace {
bool geometry_fields(SubSheetDialog& d) {
    MeasurementFields fields{std::move(d.measurement_drafts)};
    fields.input("X (mm)", d.at.x, "mm");
    fields.input("Y (mm)", d.at.y, "mm");
    fields.input("Width (mm)", d.size.x, "mm");
    fields.input("Height (mm)", d.size.y, "mm");
    d.measurement_drafts = std::move(fields.drafts);
    return d.measurement_drafts.empty();
}

NewSubSheet dialog_spec(const SubSheetDialog& d) {
    NewSubSheet spec{d.name, d.file, d.at, d.size, {}};
    std::string_view pins(d.pins);
    while (!pins.empty()) {
        const auto comma = pins.find(',');
        auto name = pins.substr(0, comma);
        while (name.starts_with(' ')) name.remove_prefix(1);
        while (name.ends_with(' ')) name.remove_suffix(1);
        spec.ports.push_back({std::string(name)});
        if (comma == pins.npos) break;
        pins.remove_prefix(comma + 1);
    }
    return spec;
}
}  // namespace

std::optional<SubSheetCommand> draw_subsheet_breadcrumbs(Editor& editor, SubSheetNavigation& nav,
                                                        SubSheetDialog& d) {
    std::optional<SubSheetCommand> result;
    ImGui::PushID(&nav);
    const auto& io = ImGui::GetIO();
    const bool keyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                          !io.WantTextInput && !ImGui::IsAnyItemActive() && editor.tool() == Editor::Tool::Select;
    if (ImGui::SmallButton("Back")) nav.back(editor);
    ImGui::SameLine();
    if (ImGui::SmallButton("Forward")) nav.forward(editor);
    ImGui::SameLine();
    if (ImGui::SmallButton("Parent") || (keyboard && (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_UpArrow, false)))))
        nav.navigate_parent(editor);
    const auto beside = [](const char* label) {
        const auto& style = ImGui::GetStyle();
        const float end = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + 2 * style.FramePadding.x +
            ImGui::CalcTextSize(label).x < end) ImGui::SameLine();
    };
    for (const auto& crumb : build_breadcrumbs(editor.viewer())) {
        beside(crumb.label.c_str());
        if (crumb.depth) {
            ImGui::TextUnformatted(">");
            ImGui::SameLine();
        }
        ImGui::PushID(static_cast<int>(crumb.sheet_index));
        if (crumb.is_current) ImGui::TextWrapped("%s", crumb.label.c_str());
        else if (ImGui::SmallButton(crumb.label.c_str())) nav.navigate_to_breadcrumb(editor, crumb.depth);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", crumb.file_name.c_str());
        ImGui::PopID();
    }
    beside("New Sub-Sheet");
    if (ImGui::SmallButton("New Sub-Sheet")) {
        d = {};
        d.at = editor.sheet().camera.center;
        ImGui::OpenPopup("New Sub-Sheet");
    }
    beside("Sync Sheet Pins / Resize");
    if (ImGui::SmallButton("Sync Sheet Pins / Resize")) {
        d = {};
        ImGui::OpenPopup("Sync Sheet Pins / Resize");
    }
    const bool creating = ImGui::BeginPopupModal("New Sub-Sheet", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (creating || ImGui::BeginPopupModal("Sync Sheet Pins / Resize", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (d.preview) {
            const auto& cmd = *d.preview;
            ImGui::Text("Update %s", cmd.parent.c_str());
            for (const auto& instance : cmd.impact.instances) ImGui::TextUnformatted(instance.name_path.c_str());
            for (const auto& name : cmd.missing) ImGui::Text("Add pin %s", name.c_str());
            for (const auto& name : cmd.orphaned) ImGui::Text("Remove pin %s", name.c_str());
            for (const auto& name : cmd.changed_shape) ImGui::Text("Update direction of %s", name.c_str());
            if (cmd.after == cmd.before) ImGui::TextUnformatted("Pins already match.");
            else if (ImGui::Button("Apply")) {
                result = std::move(d.preview);
                ImGui::CloseCurrentPopup();
            }
        } else try {
            if (creating) {
                ImGui::InputText("Name", d.name, sizeof d.name);
                ImGui::InputText("File", d.file, sizeof d.file);
                ImGui::InputText("Pins (comma separated)", d.pins, sizeof d.pins);
                const bool valid = geometry_fields(d);
                if (ImGui::Button("Preview creation") && valid) d.preview = create_subsheet_block(editor, dialog_spec(d));
            } else {
                const auto& blocks = nav.blocks(editor);
                if (blocks.empty()) ImGui::TextUnformatted("No child sheets.");
                for (const auto& block : blocks) {
                    ImGui::PushID(block.uuid.c_str());
                    if (ImGui::Selectable(block.name.c_str(), block.uuid == d.selected_uuid)) {
                        d.measurement_drafts.clear();
                        d.selected_uuid = block.uuid;
                        d.at = block.at;
                        d.size = block.size;
                    }
                    ImGui::PopID();
                }
                if (!d.selected_uuid.empty()) {
                    const bool valid = geometry_fields(d);
                    if (ImGui::Button("Move / Resize") && valid)
                        d.preview = move_resize_subsheet_block(editor, d.selected_uuid, d.at, d.size);
                    ImGui::SameLine();
                    if (ImGui::Button("Sync Sheet Pins"))
                        d.preview = sync_sheet_pins_with_child(editor, d.selected_uuid);
                }
            }
            if (!d.error.empty()) ImGui::TextUnformatted(d.error.c_str());
        } catch (const std::exception& error) {
            d.error = error.what();
        }
        if (d.error.empty() && (creating || d.preview)) ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return result;
}

void draw_subsheet_hover(const Editor& editor, SubSheetNavigation& nav, Point center, Point p, double tolerance) {
    nav.blocks(editor);
    if (const auto* block = nav.hit_test_sheet_block(p, tolerance)) {
        const auto pixel = [&](Point q) {
            const auto v = center + editor.viewer().current().camera.project(q);
            return ImVec2(static_cast<float>(v.x), static_cast<float>(v.y));
        };
        ImGui::GetWindowDrawList()->AddRect(pixel(block->at), pixel(block->at + block->size),
                                            ImGui::GetColorU32(ImGuiCol_HeaderActive), 0, 0, 2);
    }
}
#endif

}  // namespace kr::schematic
