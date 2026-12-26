// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <ostream>
#include <set>
#include <string>

namespace kr {
class LiveViewServer;

namespace detail {

struct SceneSource {
    std::string board;
    std::set<std::string> references;
    std::string mask;
    std::set<std::string> without_model;
    std::string diagnostic;
    std::map<std::string, std::string> hidden;
    bool package = false;
};

void remove_scene_folder(const std::filesystem::path& dir, std::ostream& log);
SceneSource prepare_scene(const std::string& board, const std::filesystem::path& project);
std::string filter_scene(std::string glb, const SceneSource& source, int exit_code, std::ostream& log);

// Keep the HTTP thread available while KiCad works and until Stop or Ctrl+C.
void hold_viewer(LiveViewServer& server, const std::string& board, const std::filesystem::path& project,
                 std::ostream& log, const std::function<bool()>& cancel, const std::string& command = "kicad-cli");
int view_board(const std::filesystem::path& source, int port, std::ostream& log);

}  // namespace detail
}  // namespace kr
