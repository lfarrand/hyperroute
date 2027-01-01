// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr::detail {

// Take the snapshot before the job starts. Keep the candidate bytes in memory
// until all checks pass. An absent original requires exclusive creation.
struct FileUpdate {
    std::filesystem::path path;
    std::optional<std::string> original;
    const std::string* candidate = nullptr;

    explicit FileUpdate(const std::filesystem::path& destination);
};

// For a full project replacement, a null candidate removes the checked original.
void replace_files(std::span<const FileUpdate> files, const std::function<bool()>& cancel = {});
void publish_files(std::span<const FileUpdate> files, const std::function<bool()>& cancel);

// Publish the sheets and the project files in one transaction.
void publish_with_symbol_library(const std::filesystem::path& root,
                                 std::vector<FileUpdate> files);

}  // namespace kr::detail
