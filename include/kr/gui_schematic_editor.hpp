// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_schematic.hpp"
#include "kr/schematic_editor.hpp"

#include <set>

namespace kr {

// Canvas input and output are in sheet mm. No frame clock or display state is required.
struct SchematicIntent;
struct SchematicPatchProposal;
class GuiSchematicEditor {
public:
    using Point = schematic::Point;
    using Kind = RemoveSchematicObject::Kind;
    enum class Tool { Select, Component, Power, Wire, Bus, Label, Global, Hierarchical, Junction, NoConnect };
    enum class Contact { Grid, Pin, Wire, Bus };
    struct Snap {
        Point at;
        Contact contact = Contact::Grid;
        std::string name = "Grid";
    };
    struct Object {
        Kind kind = Kind::Symbol;
        std::string id, reference, value, footprint, datasheet, mirror, library;
        std::string mpn = {};
        Tool label = Tool::Label;
        Point a, b;
        double angle = 0, width = 0;
        std::string style = "default";
        bool segment() const { return kind == Kind::Wire || kind == Kind::Bus; }
    };
    enum class Action { Apply, Undo, Redo, Coach };
    Action last_action() const { return last_action_; }
    GuiSchematicEditor();
    void set_project(const std::filesystem::path& file) { project_ = file; }
    void require_write() const;
    void new_schematic();
    void open(const std::filesystem::path& path);
    bool register_symbol_library = false;
    void save();
    void save_as(const std::filesystem::path& path);
    const auto& path() const { return path_; }
    bool dirty() const { return dirty_; }
    const auto& document() const { return *doc_; }
    const auto& viewer() const { return viewer_; }
    schematic::Sheet& sheet() { return viewer_.current(); }
    void visit(std::size_t index);
    const ExtractedSchematicNetlist& netlist() const;
    std::optional<BoardSyncReport> preview_sync() const;
    void run_erc(const std::string& cli = "kicad-cli");
    void jump(std::size_t marker);
    bool checked() const { return checked_; }

    void load_library(const std::filesystem::path& file);
    const auto& library() const { return library_; }
    const auto& recent() const { return recent_; }
    const auto& part() const { return part_; }
    const auto& ghost() const { return ghost_; }
    void choose(const std::string& id);
    void choose_quick_part(SchematicSymbol part);
    double grid() const { return grid_; }
    void set_grid(double mm);
    Snap snap_target(Point p, double radius = 0.55) const;
    Tool tool() const { return tool_; }
    void activate(Tool tool);
    std::string label = "NET1";
    bool increment = true, diagonal = false;
    double angle() const { return angle_; }
    void rotate();
    void mirror(char axis);
    void flip_corner() { vertical_ = !vertical_; }
    std::vector<Point> route(Point end) const;
    void click(Point p, double radius = 0.55);

    const auto& objects() const { return objects_; }
    const auto& selection() const { return selected_; }
    const Object* hit(Point p, double radius = 0.55) const;
    const Object* selected() const;
    // Use the selected symbol's part number. Never dereference its Datasheet URL.
    std::string datasheet_part() const;
    void select_box(Point a, Point b);
    void move(Point delta);
    void edit(const Object& replacement);
    void erase();
    std::string prepare_coach(const SchematicIntent&, const SchematicPatchProposal&) const;
    void undo();
    void redo();
    // A pending gesture has made no changes until the caller confirms this exact list.
    const auto& pending() const { return pending_; }
    void confirm(bool accept);

private:
    friend class GuiGhostReview;
    friend class GuiCommandBar;
    void replace_root(const std::string& bytes);
    using Commands = std::vector<SchematicCommand>;
    std::optional<SchematicEditor> doc_;
    SchematicEditor::Files saved_;
    std::filesystem::path path_;
    std::filesystem::path project_;
    std::string root_, part_ = "Device:R";
    schematic::Viewer viewer_;
    schematic::Sheet ghost_;
    std::optional<SchematicSymbol> quick_part_;
    std::map<std::string, SchematicLibSymbol> library_, imported_;
    std::vector<std::string> recent_;
    std::set<std::string> references_, selected_;
    std::vector<Object> objects_;
    mutable std::optional<ExtractedSchematicNetlist> nets_;
    Tool tool_ = Tool::Select;
    double grid_ = 1.27, angle_ = 0;
    std::string mirror_;
    bool dirty_ = false, checked_ = false, vertical_ = false;
    std::optional<Point> start_;
    Action action_ = Action::Apply, last_action_ = Action::Apply;
    std::optional<SheetImpact> pending_;
    SchematicGesture gesture_;
    std::string next_label_;
    std::string file() const;
    void refresh();
    void index_objects();
    SchematicSymbol symbol(Point p) const;
    void preview_part();
    void submit(Commands commands, std::string next_label = {});
    void execute(Action action, const std::optional<SheetImpact>& impact, bool confirmed = false);
    void change(Commands& commands, const Object& before, const Object& after) const;
};

}  // namespace kr
