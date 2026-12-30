// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <compare>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct UndoToast {
    std::string text;
    Box affected;
    std::optional<Box> show;  // aspect-preserving viewport in world coordinates
};

// Mirror accepted document commands, including the discarded redo tail after a fork.
class ToastHistory {
public:
    void accepted(std::string label, Box affected);
    UndoToast undo(Box viewport, double padding);
    UndoToast redo(Box viewport, double padding);
private:
    struct Action { std::string label; Box affected; };
    std::vector<Action> history_;
    std::size_t cursor_ = 0;
    UndoToast notification(std::size_t index, bool redo, Box viewport, double padding) const;
};

enum class LibraryKind { symbol, footprint, model };
struct LibraryKey {
    LibraryKind kind;
    std::string library, entry;
    auto operator<=>(const LibraryKey&) const = default;
};

// Files are exact native board/schematic bytes, indexed by project-relative path.
// Catalog values are pin or pad identifiers, including duplicates. Models have none.
using RepairFiles = std::map<std::string, std::string>;
using LibraryCatalog = std::map<LibraryKey, std::vector<std::string>>;
using LibraryReplacements = std::map<LibraryKey, LibraryKey>;
using MissingLibraries = std::map<LibraryKey, std::size_t>;
MissingLibraries missing_libraries(const RepairFiles& files, const LibraryCatalog& catalog);

class LibraryRestore {
public:
    const std::string& sha256() const { return before_hash_; }
    void restore(RepairFiles& files) const;
private:
    friend LibraryRestore repair_libraries(RepairFiles&, const LibraryCatalog&, const LibraryReplacements&);
    explicit LibraryRestore(const RepairFiles& files);
    RepairFiles before_;
    std::string before_hash_, after_hash_;
};

LibraryRestore repair_libraries(RepairFiles& files, const LibraryCatalog& catalog,
                                const LibraryReplacements& replacements);

}  // namespace kr
