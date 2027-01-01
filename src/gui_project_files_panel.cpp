// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_project_files_panel.hpp"

#include "gui_dialogs.hpp"
#include "gui_runner.hpp"
#include "kr/gui_document.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <sstream>

namespace kr {
namespace fs = std::filesystem;

void GuiProjectFilesPanel::tree(const fs::path& directory) {
    for (const auto& entry : folders[directory]) {
        const auto& path = entry.relative_path;
        auto name = gui_path_text(category ? path : path.filename());
        if (entry.kind == ProjectFileKind::Directory) {
            if (ImGui::TreeNode(name.c_str())) {
                tree(path);
                ImGui::TreePop();
            }
        } else if (ImGui::Selectable(name.c_str(), gui_generic_path(path) == selected)) {
            selected = gui_generic_path(path);
            output.clear();
        }
    }
}

void GuiProjectFilesPanel::refresh(const ProjectGitSidebar& git) {
    next_scan = 0;
    auto state = git.run("short-status");
    status = state.output;
    branches.clear();
    if (!state.ok()) return;
    auto result = git.run("branch");
    if (!result.ok()) {
        status += "\n" + result.output;
        return;
    }
    std::istringstream lines(result.output);
    for (std::string branch; std::getline(lines, branch);) branches.push_back(branch);
}

bool GuiProjectFilesPanel::draw(const GuiDocument& document, bool schematic_dirty) {
    if (!ImGui::CollapsingHeader("Project Files")) return false;
    bool switched = false;
    try {
        const auto folder = document.path().parent_path();
        if (board_folder != folder) {
            *this = {};
            board_folder = root = folder;
        }
        if (ImGui::Button("Choose folder")) {
            std::string choice;
            if (gui_pick_path_dialog(GuiDialogMode::PickFolder, "Project Files", "", gui_path_text(root), choice)) {
                *this = {};
                board_folder = folder;
                root = gui_path(choice);
            }
        }
        if (root.empty()) {
            ImGui::TextWrapped("Open a board or choose a project folder.");
            return false;
        }
        ImGui::TextWrapped("%s", gui_path_text(root).c_str());
        ProjectGitSidebar git(root);
        if (ImGui::Button("Refresh") || status.empty()) refresh(git);
        static const char* const kinds[] = {"All files", "Schematics", "Boards", "Rules", "Job sets",
                                            "Gerber", "Drill", "BOM", "Assembly", "Other"};
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##Kind", &category, kinds, IM_ARRAYSIZE(kinds))) next_scan = 0;
        if (ImGui::GetTime() >= next_scan) {
            folders.clear();
            std::optional<ProjectFileKind> filter;
            if (category) filter = static_cast<ProjectFileKind>(category);
            for (auto& entry : project_tree(root, filter)) {
                auto parent = category ? fs::path{} : entry.relative_path.parent_path();
                folders[parent].push_back(std::move(entry));
            }
            next_scan = ImGui::GetTime() + 2;
        }
        if (ImGui::BeginChild("##Files", {0, 7 * ImGui::GetTextLineHeightWithSpacing()},
                              ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
            if (folders.empty()) ImGui::TextDisabled("No files");
            else tree({});
        }
        ImGui::EndChild();
        ImGui::SeparatorText("Local Git");
        ImGui::TextWrapped("%s", status.c_str());
        auto perform = [&](LocalGitResult result, const char* success) {
            output = result.output.empty() && result.ok() ? success : result.output;
            if (result.ok()) refresh(git);
            return result.ok();
        };
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##Selected", "Relative path", &selected);
        ImGui::BeginDisabled(selected.empty());
        const bool stage = ImGui::Button("Stage file");
        const bool compare = ImGui::Button("Compare to HEAD");
        ImGui::EndDisabled();
        if (stage) perform(git.run("stage", selected), "File staged.");
        if (compare) output = git.run("summary", selected).output;
        if (ImGui::Button("Diff")) {
            output = "Unstaged\n" + git.run("diff").output + "\nStaged\n" + git.run("staged-diff").output;
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##Message", "Commit message", &message);
        ImGui::BeginDisabled(message.empty());
        const bool commit = ImGui::Button("Commit staged");
        ImGui::EndDisabled();
        if (commit && perform(git.run("commit", message), "Commit complete.")) message.clear();
        const bool blocked = document.dirty() || document.preview() || schematic_dirty;
        if (blocked) ImGui::TextWrapped("Save or discard edits before you switch branches.");
        std::string target;
        ImGui::BeginDisabled(blocked);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##Branch", "Switch branch")) {
            for (const auto& branch : branches)
                if (ImGui::Selectable(branch.c_str())) target = branch;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (!target.empty()) switched = perform(git.switch_branch(target, document, schematic_dirty),
                                                "Branch changed.");
        if (ImGui::Button("Install merge driver"))
            perform(git.set_merge_driver(true), "Git now uses hyperroute-merge. Supply it on PATH.");
        if (ImGui::Button("Remove merge driver"))
            perform(git.set_merge_driver(false), "Driver removed.");
    } catch (const std::exception& e) {
        output = e.what();
    }
    ImGui::TextWrapped("%s", output.c_str());
    return switched;
}
} // namespace kr
