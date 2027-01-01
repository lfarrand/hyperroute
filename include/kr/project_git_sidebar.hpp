// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

class GuiDocument;

enum class ProjectFileKind { Directory, Schematic, Board, Rules, Jobset, Gerber, Drill, Bom, Cpl, Other };

struct ProjectEntry {
    std::filesystem::path relative_path;
    ProjectFileKind kind;
};

// Fresh snapshot per refresh. Paths are relative to the project, with parents first.
std::vector<ProjectEntry> project_tree(const std::filesystem::path& root,
                                       std::optional<ProjectFileKind> filter = {});

struct LocalGitResult {
    int exit_code;
    std::string output;
    bool ok() const { return exit_code == 0; }
};

class ProjectGitSidebar {
   public:
    explicit ProjectGitSidebar(std::filesystem::path root);
    // Closed set of UI actions. The argument is one literal path, branch or
    // message, never a command line. Only switch_branch can change branches.
    LocalGitResult run(std::string_view action, const std::string& argument = {}) const;
    LocalGitResult switch_branch(const std::string& branch, const GuiDocument& document,
                                 bool schematic_dirty) const;
    // The host supplies the local semantic merge executable (base, ours, theirs).
    LocalGitResult set_merge_driver(bool install, const std::string& executable = "hyperroute-merge") const;

   private:
    std::filesystem::path root_;
};

}  // namespace kr
