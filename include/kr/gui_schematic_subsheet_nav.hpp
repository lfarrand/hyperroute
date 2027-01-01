// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_schematic_editor.hpp"

namespace kr::schematic {

struct SubSheetBlock {
    std::string uuid, name, file_name;
    Point at, size;
    std::vector<SchematicSheetPin> pins;
    std::size_t sheet_index = 0;
};

struct Breadcrumb {
    std::string label;
    std::size_t sheet_index;
    std::string file_name;
    std::size_t depth;
    bool is_current;
};

std::vector<Breadcrumb> build_breadcrumbs(const Viewer& viewer);

// Keep one navigator per open editor. Reset it when replacing the project.
// All canvas inputs are in sheet mm, after applying the inverse camera transform.
class SubSheetNavigation {
public:
    const std::vector<SubSheetBlock>& blocks(const GuiSchematicEditor& editor);
    // The result belongs to the current blocks() snapshot.
    const SubSheetBlock* hit_test_sheet_block(Point sheet_point_mm, double tolerance_mm = 0) const;
    bool on_canvas_double_click(GuiSchematicEditor& editor, Point sheet_point_mm, double tolerance_mm = 0);
    bool navigate_to_breadcrumb(GuiSchematicEditor& editor, std::size_t crumb_index);
    bool navigate_parent(GuiSchematicEditor& editor);
    bool back(GuiSchematicEditor& editor);
    bool forward(GuiSchematicEditor& editor);

private:
    struct Location {
        std::string path;
        Camera camera;
    };
    std::vector<Location> past_, future_;
    std::vector<SubSheetBlock> blocks_;
    std::string path_, text_;
    bool visit(GuiSchematicEditor& editor, std::size_t index);
    bool restore(GuiSchematicEditor& editor, std::vector<Location>& from, std::vector<Location>& to);
};

struct SheetPort {
    std::string name;
    std::string shape = "bidirectional";
};

struct NewSubSheet {
    std::string name, file_name;  // relative to the active parent
    Point at, size = {30.48, 20.32};
    std::vector<SheetPort> ports;
};

// A reversible in-memory transaction. Show impact and pin differences before
// applying. The host owns publication, shared-sheet confirmation and history.
struct SubSheetCommand {
    std::string root, parent, child, uuid;
    SheetImpact impact;
    std::string before, after;
    std::optional<std::string> new_child, source_child;
    std::vector<std::string> missing, orphaned, changed_shape;

    // Return a validated copy. Stale edits and invalid hierarchies throw.
    SchematicEditor::Files apply(const SchematicEditor::Files& files, bool undo = false) const;
};

SubSheetCommand create_subsheet_block(const GuiSchematicEditor& editor, const NewSubSheet& spec);
SubSheetCommand move_resize_subsheet_block(const GuiSchematicEditor& editor, const std::string& uuid,
                                          Point at, Point size);
// Child labels are authoritative. Explicit renames retain the old contact and UUID.
SubSheetCommand sync_sheet_pins_with_child(const GuiSchematicEditor& editor, const std::string& uuid,
                                          const std::map<std::string, std::string>& renames = {});

#ifdef KR_HAS_IMGUI
struct SubSheetDialog {
    char name[128] = {}, file[256] = {}, pins[512] = {};
    Point at, size = {30.48, 20.32};
    std::string error, selected_uuid;
    std::map<std::string, std::string> measurement_drafts;
    std::optional<SubSheetCommand> preview;
};

// Draw in the header. A confirmed command is returned once for the host to submit.
std::optional<SubSheetCommand> draw_subsheet_breadcrumbs(GuiSchematicEditor& editor,
                                                        SubSheetNavigation& nav, SubSheetDialog& dialog);
// Draw inside the canvas clip rectangle while hovered.
void draw_subsheet_hover(const GuiSchematicEditor& editor, SubSheetNavigation& nav,
                         Point canvas_center_px, Point sheet_point_mm, double tolerance_mm = 0);
#endif

}  // namespace kr::schematic
