// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include "kr/undo_toast_lib_repair.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace kr {

class LibraryRepair;
namespace replay { struct NativeFrame; }
struct GuiBuild {
    std::vector<std::shared_ptr<const replay::NativeFrame>> frames;
    std::uint64_t elapsed_ms = 0;
};

struct GuiDesign {
    std::string board;
    std::optional<std::string> project;
    std::optional<std::string> rules;
    // The byte offset locates the record in this revision. The key identifies it across revisions.
    std::map<std::size_t, std::string> object_keys;
    std::string root_sheet = {};
    std::map<std::string, std::string> sheets = {};
};

struct GuiSnapshot {
    const std::uint64_t revision;
    const std::shared_ptr<const GuiDesign> design;
};

struct GuiCommand {
    std::uint64_t base_revision = 0;
    KiCadEditSet edits;
    // An absent value keeps the companion file intact.
    std::optional<std::string> project;
    std::optional<std::string> rules;
};

enum class GuiPcbTool { Select, Route, Pair, Via, Place };

struct GuiToolSettings {
    std::string layer;
    int width_nm = 250000, gap_nm = 200000, grid_nm = 100000;
    int diameter_nm = 600000, drill_nm = 300000;
    std::string via = "Through", angle = "45";
    bool operator==(const GuiToolSettings&) const = default;
};

// Only the desktop thread owns the document. Give each worker a snapshot.
class GuiDocument {
public:
    enum class Action { Edit, Undo, Redo };
    Action last_action() const { return action_; }
    using LinkFile = void(const std::filesystem::path&, const std::filesystem::path&, std::error_code&);
    explicit GuiDocument(LinkFile& link_file = std::filesystem::create_hard_link) : link_file_(link_file) {}
    GuiDocument(const GuiDocument&) = delete;
    GuiDocument& operator=(const GuiDocument&) = delete;

    void close();
    bool view_only() const;
    void set_view_only(bool enabled);
    void open(const std::filesystem::path& board);
    const std::filesystem::path& path() const { return path_; }
    std::uint64_t revision() const { return revision_; }
    GuiSnapshot snapshot() const;
    static GuiSnapshot inspect(GuiDesign design);
    // Use this identity for desktop caches. Worker snapshots remain independent.
    std::shared_ptr<const GuiDesign> current_design() const { return history_.at(cursor_).design; }
    const GuiDesign* preview() const { return preview_.get(); }
    std::weak_ptr<const GuiDesign> preview_handle() const { return preview_; }
    bool dirty() const { return !history_.empty() && history_[cursor_].design != saved_; }
    bool can_undo() const { return cursor_ != 0; }
    bool can_redo() const { return cursor_ + 1 < history_.size(); }

    GuiPcbTool tool() const { return tool_; }
    const GuiToolSettings& settings() const { return history_.at(cursor_).settings; }
    const auto& selection() const { return selection_; }
    void activate(GuiPcbTool tool) { tool_ = tool; selection_.clear(); }

    void attach_schematic();
    void apply_project(GuiDesign candidate, std::uint64_t base_revision);
    void stage(const GuiCommand& command);
    void apply_placement(const KiCadPcb& pcb, std::uint64_t base_revision, GuiBuild build = {});
    const GuiBuild& last_build() const { return build_; }
    void accept(std::string label = {});
    void cancel() { preview_.reset(); }
    void undo();
    void redo();
    std::optional<UndoToast> history_toast(Box viewport, double padding) const;
    void apply_repair(const LibraryRepair& repair);
    bool can_restore() const;
    bool redo_repair() const { return can_redo() && actions_[cursor_].repair; }
    void restore();
    void save();
    void save_as(const std::filesystem::path& board);

private:
    struct Entry {
        std::shared_ptr<const GuiDesign> design;
        GuiToolSettings settings;
        bool keeps_indices;
    };
    struct ActionRecord {
        GuiHistoryAction edit;
        std::shared_ptr<const LibraryRepair> repair;
    };
    std::vector<ActionRecord> actions_;
    Action action_ = Action::Edit;
    GuiBuild build_;
    std::uint64_t announced_revision_ = 0;
    bool redone_ = false;
    void commit(Entry entry, std::shared_ptr<const LibraryRepair> repair);
    void replay(bool forward);
    void check_source() const;
    LinkFile& link_file_;
    std::filesystem::path path_;
    std::uint64_t revision_ = 0;
    friend class GuiInspector;
    void push(Entry entry);
    std::vector<Entry> history_;
    GuiPcbTool tool_ = GuiPcbTool::Select;
    // Top-level record indices are valid across field edits only.
    std::set<std::size_t> selection_;
    std::size_t cursor_ = 0;
    std::shared_ptr<const GuiDesign> saved_;
    std::string saved_hr_;  // exact bytes for conflict detection, including non-default compression
    std::shared_ptr<const GuiDesign> preview_;
};

}  // namespace kr
