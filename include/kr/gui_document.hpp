// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace kr {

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

// Only the desktop thread owns the document. Give each worker a snapshot.
class GuiDocument {
public:
    using LinkFile = void(const std::filesystem::path&, const std::filesystem::path&, std::error_code&);
    explicit GuiDocument(LinkFile& link_file = std::filesystem::create_hard_link) : link_file_(link_file) {}
    GuiDocument(const GuiDocument&) = delete;
    GuiDocument& operator=(const GuiDocument&) = delete;

    void close();
    void open(const std::filesystem::path& board);
    const std::filesystem::path& path() const { return path_; }
    std::uint64_t revision() const { return revision_; }
    GuiSnapshot snapshot() const;
    const GuiDesign* preview() const { return preview_.get(); }
    bool dirty() const { return !history_.empty() && history_[cursor_] != saved_; }
    bool can_undo() const { return cursor_ != 0; }
    bool can_redo() const { return cursor_ + 1 < history_.size(); }

    void attach_schematic();
    void apply_project(GuiDesign candidate, std::uint64_t base_revision);
    void stage(const GuiCommand& command);
    void apply_placement(const KiCadPcb& pcb, std::uint64_t base_revision);
    void accept();
    void cancel() { preview_.reset(); }
    void undo();
    void redo();
    void save();
    void save_as(const std::filesystem::path& board);

private:
    void check_source() const;
    LinkFile& link_file_;
    std::filesystem::path path_;
    std::uint64_t revision_ = 0;
    std::vector<std::shared_ptr<const GuiDesign>> history_;
    std::size_t cursor_ = 0;
    std::shared_ptr<const GuiDesign> saved_;
    std::string saved_hr_;  // exact bytes for conflict detection, including non-default compression
    std::shared_ptr<const GuiDesign> preview_;
};

}  // namespace kr
