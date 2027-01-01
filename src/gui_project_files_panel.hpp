// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/project_git_sidebar.hpp"
#include <map>

namespace kr {
struct GuiProjectFilesPanel {
    std::filesystem::path root;
    std::string selected, message, output, status;
    std::vector<std::string> branches;
    int category = 0;
    // True asks the host to reload clean editors after a branch switch.
    bool draw(const GuiDocument& document, bool schematic_dirty);

private:
    std::map<std::filesystem::path, std::vector<ProjectEntry>> folders;
    std::filesystem::path board_folder;
    double next_scan = 0;
    void tree(const std::filesystem::path& directory);
    void refresh(const ProjectGitSidebar& git);
};
} // namespace kr
