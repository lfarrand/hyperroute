// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "imgui.h"
#include "kr/gui_pcb.hpp"
#include "kr/keymap_presets.hpp"
#include "kr/project_git_sidebar.hpp"
#include <array>

namespace kr {

struct DesktopProject {
    std::filesystem::path file;
    std::vector<ProjectEntry> files;
    bool matches(std::string_view query, const ProjectEntry* entry = nullptr) const;
};

struct BoardInformation {
    std::size_t layers, nets, components, pads, tracks, vias, polygons;
};

struct GuiDesktop {
    enum class Layout { Restore, Tabs, Split };
    static constexpr const char* menus[] = {
        "File", "Edit", "View", "Place", "Route", "Inspect", "Tools", "Preferences", "Help"};
    static constexpr const char* presets[] = {
        "HyperRoute Classic", "KiCad 10", "Altium two-key chords", "EAGLE aliases"};
    static constexpr const char* panes[] = {
        "2D PCB", "Schematic", "3D", "Thermal Figure", "Explorer", "Inspector"};
    static constexpr const char* kinds[] = {"Edges", "Polygons", "Tracks", "Arcs", "Vias", "Parts", "Pads"};

    bool enabled = false;
    Layout layout = Layout::Restore;
    const char* focus = nullptr;
    std::string query, message, rules;
    std::vector<DesktopProject> projects;
    unsigned filter = ~0u;
    bool grid = true, sheet_properties = false, show_rules = false;
    void add_project(const std::filesystem::path& path);
    void dock(ImGuiID id, ImVec2 size);
    static BoardInformation information(const GuiPcb& pcb);
    static ImU32 color(KeymapPreset preset, std::string_view name, std::size_t index, ImU32 classic);
    static std::string layout_settings(std::string_view ini);
};

} // namespace kr
