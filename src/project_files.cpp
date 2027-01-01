// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_git_sidebar.hpp"

#include "gui_runner.hpp"
#include "project_files.hpp"

#include <algorithm>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kr {
namespace fs = std::filesystem;

namespace project_files {
bool linked(const fs::path& path) {
#ifdef _WIN32
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    const auto error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
#else
    return fs::is_symlink(path);
#endif
}

bool local(const fs::path& path) {
    const auto full = fs::absolute(path);
#ifdef _WIN32
    if (full.root_name().native().size() != 2 || GetDriveTypeW(full.root_path().c_str()) != DRIVE_FIXED)
        return false;
#endif
    auto current = full.root_path();
    for (const auto& part : full.relative_path()) {
        if (part == "..") return false;
        current /= part;
        if (linked(current)) return false;
    }
    return true;
}
} // namespace project_files

namespace {
using Kind = ProjectFileKind;

Kind classify(std::string name) {
    for (auto& c : name)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    auto dot = name.rfind('.');
    auto ext = dot == std::string::npos ? std::string{} : name.substr(dot);
    if (ext == ".kicad_sch") return Kind::Schematic;
    if (ext == ".kicad_pcb") return Kind::Board;
    if (ext == ".kicad_dru" || ext == ".kicad_pro") return Kind::Rules;
    if (ext == ".hrjob") return Kind::Jobset;
    if (ext == ".drl" || ext == ".xln" || ext == ".exc" || ext == ".drill") return Kind::Drill;
    if (ext == ".gbr" || ext == ".ger" || ext == ".gerber" || ext == ".gbrjob" || ext == ".gm1" ||
        ext == ".gko" ||
        (ext.size() == 4 && ext.starts_with(".g") &&
         (ext[2] == 't' || ext[2] == 'b' || ext[2] == 'p' || ext[2] == 'l')))
        return Kind::Gerber;
    if (ext == ".bom" || name.find("bom") != std::string::npos) return Kind::Bom;
    if (ext == ".pos" || ext == ".cpl" || name.find("cpl") != std::string::npos ||
        name.find("assembly") != std::string::npos || name.find("pick-place") != std::string::npos ||
        name.find("pickplace") != std::string::npos || name.find("pnp") != std::string::npos)
        return Kind::Cpl;
    return Kind::Other;
}

} // namespace

std::vector<ProjectEntry> project_tree(const fs::path& root, std::optional<Kind> filter) {
    if (!project_files::local(root)) throw std::invalid_argument("Select a local folder without links.");
    std::vector<ProjectEntry> entries;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        const auto name = gui_generic_path(it->path().filename());
        if (project_files::linked(it->path()) || name == ".git" || name == "build" || name == "CMakeFiles" ||
            name == "__pycache__" || name == ".cache" || name.starts_with("build-") ||
            name.starts_with("cmake-build-") || name.starts_with("~") || name.ends_with("~") ||
            name.ends_with(".tmp")) {
            it.disable_recursion_pending();
            continue;
        }
        const auto kind = it->is_directory() ? Kind::Directory : classify(name);
        if ((!filter || kind == *filter) && (kind == Kind::Directory || it->is_regular_file()))
            entries.push_back({it->path().lexically_relative(root), kind});
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.relative_path.generic_u8string() < b.relative_path.generic_u8string();
    });
    return entries;
}

}  // namespace kr
