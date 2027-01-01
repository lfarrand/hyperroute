// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/undo_toast_lib_repair.hpp"

#include <filesystem>

namespace kr {

// Resolve a project-local target against the same tables used by the resource audit.
std::string library_reference(const LibraryKey& key);
LibraryKey library_key(LibraryKind kind, const std::string& reference);

class LibraryRepair {
public:
    explicit LibraryRepair(const std::filesystem::path& board);
    const MissingLibraries& missing() const { return missing_; }
    const RepairFiles& preview() const { return after_; }
    std::size_t count() const { return count_; }
    void discard_preview() { after_.clear(); count_ = 0; }
    void prepare(const LibraryReplacements& replacements);

private:
    friend class GuiDocument;
    std::filesystem::path board_;
    std::string name_;
    RepairFiles before_, after_;
    MissingLibraries missing_;
    LibraryReplacements targets_;
    std::size_t count_ = 0;
    void publish(const std::filesystem::path& board, bool forward) const;
};

}  // namespace kr
