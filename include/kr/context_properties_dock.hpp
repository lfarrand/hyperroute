// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::inspector {

enum class Tool { Select, Route, Differential, PlaceVia, PlaceText };
enum class Kind { Footprint, Track, Via, Pad, Zone, Text };
enum class Field { Layer, Width, Gap, ViaStructure, Angle, Grid, Locked, NetClass, Text, Clearance, Drill };
using Fields = std::map<Field, std::string>;

struct Object {
    Kind kind;
    // Only supplied fields are editable. Keep raw spelling for lossless Undo.
    Fields fields;
    bool operator==(const Object&) const = default;
};

struct State {
    // Persist this with the editor's preferences, independently of selection.
    bool visible = true, right_side = true;
    unsigned width_px = 320;
    std::map<Tool, Fields> defaults;
    State();
    bool operator==(const State&) const = default;
};

// Owned by the UI thread. Replace objects by stable key and advance revision
// on any external design edit, Undo or Redo. Focus changes need no revision.
struct Model {
    std::uint64_t revision = 0;
    State state;
    Tool active = Tool::Select;
    std::map<std::string, Object> objects;
    std::vector<std::string> selection;
};

struct Row {
    Field field;
    std::size_t count;
    std::optional<std::string> shared; // nullopt denotes mixed, even for literal text "<Mixed>"
    std::string display() const { return shared.value_or("<Mixed>"); }
};

// Tool defaults take focus while a placement/routing tool owns the pointer.
// Select mode aggregates the union of applicable fields over selected IDs.
// Length edits require an explicit mm, mil or um suffix.
class Dock {
  public:
    explicit Dock(Model& model) : model_(model), seen_(model.revision) {}
    std::vector<Row> rows() const;
    bool edit(Field field, std::string_view value);
    bool undo();
    bool redo();

  private:
    struct Change {
        Tool tool;
        std::string key;
        Field field;
        std::string other;
    };
    using Batch = std::vector<Change>;
    void refresh();
    bool transfer(std::vector<Batch>& source, std::vector<Batch>& destination);
    void apply(Batch& batch);
    Model& model_;
    std::uint64_t seen_;
    std::vector<Batch> past_, future_;
};

} // namespace kr::inspector
