// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_editor.hpp"

#include "gui_runner.hpp"
#include "file_set.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace kr {
namespace {
namespace fs = std::filesystem;

void require(bool valid, const std::string& message) {
    if (!valid) throw std::invalid_argument(message);
}

std::string sheet_file(const fs::path& parent, const std::string& name) {
    const auto file = (parent / gui_path(name)).lexically_normal();
    require(!name.empty() && name.find_first_of("\\:$") == std::string::npos &&
            name.find('\0') == std::string::npos && !file.has_root_path() &&
            *file.begin() != ".." && file.extension() == ".kicad_sch",
            "Invalid sheet file " + name);
    return gui_generic_path(file);
}

std::string uuid(const KiCadSExpr& node) {
    const auto* id = node.find("uuid");
    require(id && !id->atom_at(1).empty() && id->atom_at(1).find('/') == std::string::npos,
            "The sheet has no valid UUID.");
    return id->atom_at(1);
}

std::string property(const KiCadSExpr& sheet, const std::string& key) {
    for (auto* field : sheet.find_all("property")) {
        if (field->atom_at(1) == key) return field->atom_at(2);
    }
    throw std::invalid_argument("The sheet has no " + key);
}

void check_notice(const SheetImpact& impact, const std::optional<SheetImpact>& confirmed) {
    require(impact.instances.size() == 1 || confirmed == impact, "Confirm all the sheet instances.");
}

void inspect(const KiCadSExpr& root) {
    require(root.head() == "kicad_sch", "Invalid schematic.");
    std::set<std::string> ids;
    for (const auto& node : root.items) {
        if (node.is_list && node.find("uuid")) {
            require(ids.insert(uuid(node)).second, "Two objects have the same UUID.");
        }
    }
}

SchematicEditSpec edit(const SchematicCommand& command) {
    SchematicEditSpec spec;
    std::visit([&](const auto& object) {
        using T = std::decay_t<decltype(object)>;
        if constexpr (std::is_same_v<T, SchematicSymbol>) spec.add_symbols.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicSymbolUpdate>) spec.update_symbols.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicLibSymbol>) spec.add_lib_symbols.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicWire>) spec.add_wires.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicBus>) spec.add_buses.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicBusEntry>) spec.add_bus_entries.push_back(object);
        else if constexpr (std::is_same_v<T, AddJunction>) spec.add_junctions.push_back(object.point);
        else if constexpr (std::is_same_v<T, SchematicLabel>) spec.add_labels.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicGlobalLabel>) spec.add_global_labels.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicHierarchicalLabel>) spec.add_hierarchical_labels.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicLabelUpdate>) spec.update_labels.push_back(object);
        else if constexpr (std::is_same_v<T, SchematicNoConnect>) spec.add_no_connects.push_back(object);
        else {
            require(!object.uuid.empty(), "Select an object before removal.");
            SchematicRemoveTarget target;
            target.uuid = object.uuid;
            using enum RemoveSchematicObject::Kind;
            switch (object.kind) {
                case Symbol: spec.remove_symbols.push_back(target); break;
                case Wire: spec.remove_wires.push_back(target); break;
                case Bus: spec.remove_buses.push_back(target); break;
                case BusEntry: spec.remove_bus_entries.push_back(target); break;
                case Junction: spec.remove_junctions.push_back(target); break;
                case Label: spec.remove_labels.push_back(target); break;
                case NoConnect: spec.remove_no_connects.push_back(target); break;
            }
        }
    }, command);
    return spec;
}

using detail::JsonValue;
const JsonValue& field(const JsonValue& node, const char* key, JsonValue::Kind kind) {
    const auto it = node.obj_val.find(key);
    require(it != node.obj_val.end() && it->second.kind == kind, std::string("Invalid ERC field ") + key);
    return it->second;
}

const std::string& value(const JsonValue& node, const char* key) {
    return field(node, key, JsonValue::Kind::String).str_val;
}

struct TemporaryProject {
    fs::path dir;
    TemporaryProject() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("kr-erc-" + std::to_string(random()));
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot make the ERC directory.");
    }
    ~TemporaryProject() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
};

}  // namespace

SchematicEditor::SchematicEditor(std::string root, Files files, std::string project_settings)
    : root_(std::move(root)), files_(std::move(files)), settings_(std::move(project_settings)) {
    require(sheet_file({}, root_) == root_ && !gui_path(root_).has_parent_path(),
            "Put the root sheet in the project directory.");
    std::set<std::string> active;
    // Visit a shared file once for each path. Only a return to an ancestor is a cycle.
    const auto visit = [&](auto&& self, SheetInstance instance) -> void {
        const auto& file = instance.file;
        require(active.size() < 128 && active.insert(file).second, "Invalid sheet hierarchy.");
        require(files_.contains(file), "Missing sheet " + file);
        const auto root_node = parse_kicad_sexpr(files_.at(file));
        inspect(root_node);
        if (instance.uuid_path.empty()) instance.uuid_path = "/" + uuid(root_node);
        instances_[file].push_back(instance);
        for (const auto* child : root_node.find_all("sheet")) {
            const auto name = property(*child, "Sheetname");
            const auto path = sheet_file(gui_path(file).parent_path(), property(*child, "Sheetfile"));
            self(self, {path, instance.name_path + name + "/", instance.uuid_path + "/" + uuid(*child)});
        }
        active.erase(file);
    };
    visit(visit, {root_, "/", ""});
}

void SchematicEditor::rename_root(const std::string& name) {
    if (name == root_) return;
    require(sheet_file({}, name) == name && !gui_path(name).has_parent_path() && !files_.contains(name),
            "Choose a root filename distinct from the child sheets.");
    auto file = files_.extract(root_);
    file.key() = name;
    files_.insert(std::move(file));
    auto root = instances_.extract(root_);
    root.key() = name;
    for (auto& instance : root.mapped()) instance.file = name;
    instances_.insert(std::move(root));
    for (auto* stack : {&undo_, &redo_})
        for (auto& step : *stack) if (step.file == root_) step.file = name;
    root_ = name;
    invalidate();
}

SheetImpact SchematicEditor::preview(const std::string& file) const {
    return {revision_, instances_.at(file)};
}

bool SchematicEditor::apply(const SchematicGesture& gesture, const std::optional<SheetImpact>& confirmed) {
    const auto impact = preview(gesture.file);
    check_notice(impact, confirmed);
    auto& current = files_.at(gesture.file);
    auto next = current;
    auto dots = parse_kicad_sexpr(current).find_all("junction").size();
    const auto project = gui_path_text(gui_path(root_).stem());
    for (const auto& command : gesture.commands) {
        auto spec = edit(command);
        spec.target_sheet = gesture.file;
        dots += spec.add_junctions.size();
        if (!spec.remove_junctions.empty()) {
            require(dots != 0, "The sheet has no junction.");
            --dots;
        }
        next = apply_schematic_edits(next, spec, project, impact.instances.front().uuid_path).updated_text;
    }
    if (next == current) return false;
    const auto updated = parse_kicad_sexpr(next);
    inspect(updated);
    require(updated.find_all("junction").size() == dots, "The junction count changed without a command.");
    undo_.push_back({gesture.file, {}});
    undo_.back().text.swap(current);
    current.swap(next);
    redo_.clear();
    invalidate();
    return true;
}

bool SchematicEditor::restore(std::vector<Step>& from, std::vector<Step>& to,
                              const std::optional<SheetImpact>& confirmed) {
    if (from.empty()) return false;
    auto& step = from.back();
    check_notice(preview(step.file), confirmed);
    auto& current = files_.at(step.file);
    to.push_back({step.file, {}});
    to.back().text.swap(current);
    current.swap(step.text);
    from.pop_back();
    invalidate();
    return true;
}

std::optional<SheetImpact> SchematicEditor::preview_undo() const {
    if (undo_.empty()) return {};
    return preview(undo_.back().file);
}

std::optional<SheetImpact> SchematicEditor::preview_redo() const {
    if (redo_.empty()) return {};
    return preview(redo_.back().file);
}

bool SchematicEditor::undo(const std::optional<SheetImpact>& confirmed) {
    return restore(undo_, redo_, confirmed);
}

bool SchematicEditor::redo(const std::optional<SheetImpact>& confirmed) {
    return restore(redo_, undo_, confirmed);
}

void SchematicEditor::replace_root(const std::string& bytes) {
    const SchematicEditor check(root_, {{root_, bytes}}, settings_);
    auto& current = files_.at(root_);
    require(files_.size() == 1 && uuid(parse_kicad_sexpr(bytes)) == uuid(parse_kicad_sexpr(current)),
            "The edit must keep the same root sheet.");
    undo_.push_back({root_, current});
    current = bytes;
    redo_.clear();
    invalidate();
}

void SchematicEditor::invalidate() {
    ++revision_;
    markers_.clear();
    selection_.reset();
}

SchematicMarker SchematicEditor::select(std::size_t index) {
    auto marker = markers_.at(index);
    selection_ = index;
    return marker;
}

void SchematicEditor::bind_erc(std::uint64_t checked_revision, std::string_view json) {
    require(checked_revision == revision_, "The schematic changed after the check.");
    JsonValue report;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(report, error)) throw std::invalid_argument(error);
    require(value(report, "kicad_version") == "10.0.9" && value(report, "coordinate_units") == "mm" &&
            value(report, "source") == root_, "The ERC report does not match this project.");
    std::map<std::string, SheetInstance> paths;
    for (const auto& [file, sheets] : instances_) {
        for (const auto& sheet : sheets) paths.emplace(sheet.uuid_path, sheet);
    }
    std::vector<SchematicMarker> found;
    using enum JsonValue::Kind;
    for (const auto& sheet : field(report, "sheets", Array).arr_val) {
        const auto path = value(sheet, "uuid_path");
        require(paths.contains(path), "Unknown or repeated ERC sheet " + path);
        for (const auto& violation : field(sheet, "violations", Array).arr_val) {
            const auto& items = field(violation, "items", Array).arr_val;
            require(!items.empty(), "The ERC marker has no position.");
            // KiCad puts the main item first. Other items can be on a different sheet.
            const auto& item = items.front();
            const auto& pos = field(item, "pos", Object);
            found.push_back({paths.at(path), value(violation, "type"), value(violation, "severity"),
                             value(violation, "description"), value(item, "uuid"),
                             field(pos, "x", Number).num_val, field(pos, "y", Number).num_val});
        }
        paths.erase(path);
    }
    markers_.swap(found);
    selection_.reset();
}

void SchematicEditor::use_companion_library() {
    Files converted;
    for (const auto& [name, sheet] : files_) converted.emplace(name, use_companion_symbols(sheet));
    if (files_ == converted) return;
    files_.swap(converted);
    invalidate();
}

void SchematicEditor::run_erc(const std::string& cli, bool register_symbol_library) {
    const auto checked = revision_;
    TemporaryProject project;
    std::vector<GeneratedSchematicFile> copies;
    for (const auto& [file, sheets] : instances_) {
        const auto& text = files_.at(file);
        copies.push_back({file, register_symbol_library ? use_companion_symbols(text) : text, {}});
    }
    if (!settings_.empty()) {
        copies.push_back({gui_path_text(gui_path(root_).replace_extension(".kicad_pro")), settings_, {}});
    }
    write_schematic_project_files(gui_path_text(project.dir), copies);
    if (register_symbol_library) detail::publish_with_symbol_library(project.dir / gui_path(root_), {});
    GuiProcessRunner process;
    if (process.start(cli, {"sch", "erc", "--format", "json", "--units", "mm", "--output",
                            gui_path_text(project.dir / "report.json"), gui_path_text(project.dir / gui_path(root_))},
                      gui_path_text(project.dir))) {
        while (process.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto result = process.snapshot();
    if (result.status != GuiRunStatus::Finished || result.exit_code != 0) {
        std::string message = "KiCad ERC failed. " + result.status_detail;
        for (const auto& line : result.lines) message += "\n" + line;
        throw std::runtime_error(message);
    }
    std::ifstream input(project.dir / "report.json", std::ios::binary);
    if (!input) throw std::runtime_error("KiCad did not write the ERC report.");
    bind_erc(checked, std::string(std::istreambuf_iterator<char>(input), {}));
}

}  // namespace kr
