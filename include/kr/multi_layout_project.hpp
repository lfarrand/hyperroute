// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/sync_sch_pcb_workflow.hpp"

#include <cstdint>
#include <optional>

namespace kr {

using LayoutId = std::uint64_t;

struct LayoutFiles {
    std::string board;
    std::optional<std::string> project, rules;
    bool operator==(const LayoutFiles&) const = default;
};

struct LayoutParity {
    bool passed;
    std::string report;
};

struct BoardLayout {
    std::string name;
    std::filesystem::path root_sheet, board, outputs;
    bool needs_sync = true, needs_check = true;
    std::optional<LayoutParity> last_check;

    const LayoutFiles& current() const { return history_.back(); }
    bool can_undo() const { return history_.size() > 1; }
    bool dirty() const { return current() != saved_; }

private:
    friend class MultiLayoutProject;
    BoardLayout() = default;
    LayoutFiles saved_;
    std::vector<LayoutFiles> history_;
};

// Desktop-thread registry. Layout IDs and file paths survive display name changes.
// Only creation and explicit save write design files. Removal only detaches a layout.
class MultiLayoutProject {
public:
    explicit MultiLayoutProject(const std::filesystem::path& root_sheet);
    const auto& layouts() const { return layouts_; }
    const BoardLayout& layout(LayoutId id) const { return layouts_.at(id); }
    std::optional<LayoutId> active() const { return active_; }

    LayoutId bind(std::string name, const std::filesystem::path& existing_board);
    LayoutId create_empty(std::string name, const std::filesystem::path& board, unsigned layers = 2,
                          std::optional<std::string> project = "{}\n",
                          std::optional<std::string> rules = "(version 1)\n");
    LayoutId copy(LayoutId source, std::string name, const std::filesystem::path& board);
    void rename(LayoutId id, std::string name);
    void select(LayoutId id);
    void remove(LayoutId id);

    void edit(LayoutId id, LayoutFiles files);
    void undo(LayoutId id);
    void save(LayoutId id);

    // Call on a sheet notification. Both operations also refresh before and
    // after a tool runs. The runner receives only disposable paths.
    bool refresh();
    BoardSyncReport synchronize(LayoutId id, const SyncChecks& checks, const BoardSyncOptions& options = {});
    void check_parity(LayoutId id, const SyncChecks& checks = {});

private:
    void check_name(const std::string& name, LayoutId except = 0) const;
    LayoutId add(std::string name, const std::filesystem::path& board, std::optional<LayoutFiles> initial);
    std::filesystem::path root_;
    std::map<std::string, std::string> sheets_;
    std::uint64_t sheet_revision_ = 0;
    std::map<LayoutId, BoardLayout> layouts_;
    LayoutId next_ = 1;
    std::optional<LayoutId> active_;
};

}  // namespace kr
