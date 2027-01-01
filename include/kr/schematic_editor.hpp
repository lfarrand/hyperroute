// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/schematic_writer.hpp"

#include <cstdint>
#include <variant>

namespace kr {

struct AddJunction {
    SchematicJunction point;
};

struct RemoveSchematicObject {
    enum class Kind { Symbol, Wire, Bus, BusEntry, Junction, Label, NoConnect };
    Kind kind;
    std::string uuid;
};

// To change a segment, remove it and add its replacement with the same UUID.
using SchematicCommand = std::variant<SchematicSymbol, SchematicSymbolUpdate, SchematicLibSymbol,
                                      SchematicWire, SchematicBus, SchematicBusEntry, AddJunction,
                                      SchematicLabel, SchematicGlobalLabel, SchematicHierarchicalLabel,
                                      SchematicLabelUpdate, SchematicNoConnect, RemoveSchematicObject>;

struct SchematicGesture {
    std::string file;
    std::vector<SchematicCommand> commands;
};

struct SheetInstance {
    std::string file;
    std::string name_path;
    std::string uuid_path;
    bool operator==(const SheetInstance&) const = default;
};

struct SheetImpact {
    std::uint64_t revision;
    std::vector<SheetInstance> instances;
    bool operator==(const SheetImpact&) const = default;
};

struct SchematicMarker {
    SheetInstance sheet;
    std::string type;
    std::string severity;
    std::string description;
    std::string item_uuid;
    double x_mm;
    double y_mm;
};

class SchematicEditor {
public:
    using Files = std::map<std::string, std::string>;

    // Supply the sheet texts and, if available, the contents of the .kicad_pro file.
    SchematicEditor(std::string root, Files files, std::string project_settings = {});
    const Files& files() const { return files_; }
    std::uint64_t revision() const { return revision_; }
    // Save As keeps the edit history and the UUID paths of every instance.
    void rename_root(const std::string& name);
    void use_companion_library();

    // Show all the instances to the operator. Pass the preview back only after confirmation.
    SheetImpact preview(const std::string& file) const;
    bool apply(const SchematicGesture& gesture, const std::optional<SheetImpact>& confirmed = {});
    std::optional<SheetImpact> preview_undo() const;
    std::optional<SheetImpact> preview_redo() const;
    bool undo(const std::optional<SheetImpact>& confirmed = {});
    bool redo(const std::optional<SheetImpact>& confirmed = {});

    // Run KiCad on a private copy. A worker can also return the JSON for a specified revision.
    void run_erc(const std::string& cli = "kicad-cli", bool register_symbol_library = false);
    void bind_erc(std::uint64_t checked_revision, std::string_view json);
    const std::vector<SchematicMarker>& markers() const { return markers_; }
    SchematicMarker select(std::size_t index);
    std::optional<std::size_t> selection() const { return selection_; }

private:
    friend class GuiSchematicEditor;
    void replace_root(const std::string& bytes);
    struct Step {
        std::string file;
        std::string text;
    };
    bool restore(std::vector<Step>& from, std::vector<Step>& to,
                 const std::optional<SheetImpact>& confirmed);
    void invalidate();

    std::string root_;
    Files files_;
    std::string settings_;
    std::map<std::string, std::vector<SheetInstance>> instances_;
    std::vector<Step> undo_, redo_;
    std::uint64_t revision_ = 0;
    std::vector<SchematicMarker> markers_;
    std::optional<std::size_t> selection_;
};

}  // namespace kr
