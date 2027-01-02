// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_app.hpp"
#include "gui_dialogs.hpp"
#include "project_files.hpp"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <utility>

namespace kr {
namespace fs = std::filesystem;

namespace {
bool contains(std::string_view value, std::string_view query) {
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : int(c); };
    return query.empty() || std::search(value.begin(), value.end(), query.begin(), query.end(),
        [&](char a, char b) { return lower(a) == lower(b); }) != value.end();
}
} // namespace

bool DesktopProject::matches(std::string_view query, const ProjectEntry* entry) const {
    if (contains(gui_path_text(file.filename()), query)) return true;
    const auto test = [&](const ProjectEntry& e) { return contains(gui_generic_path(e.relative_path), query); };
    return entry ? test(*entry) : std::any_of(files.begin(), files.end(), test);
}

void GuiDesktop::add_project(const fs::path& path) {
    if (path.extension() != ".kicad_pro" || !project_files::local(path) || !fs::is_regular_file(path))
        throw std::invalid_argument("Select a local .kicad_pro file.");
    DesktopProject project{fs::absolute(path).lexically_normal(), {}};
    for (const auto& e : project_tree(project.file.parent_path())) {
        if (e.kind == ProjectFileKind::Board || e.kind == ProjectFileKind::Schematic ||
            e.relative_path.extension() == ".kicad_dru") project.files.push_back(e);
    }
    for (auto& item : projects) {
        if (item.file == project.file) {
            item = std::move(project);
            return;
        }
    }
    projects.push_back(std::move(project));
}

BoardInformation GuiDesktop::information(const GuiPcb& pcb) {
    const auto& b = pcb.board();
    std::size_t pads = 0;
    for (const auto& part : b.footprints) pads += part.pads.size();
    return {pcb.layers().size(), b.nets.size(), b.footprints.size(), pads,
            b.segments.size() + b.arcs.size(), b.vias.size(), b.zones.size()};
}

ImU32 GuiDesktop::color(KeymapPreset preset, std::string_view name, std::size_t index, ImU32 classic) {
    if (preset == KeymapPreset::AltiumTwoKeyChords) {
        if (name == "F.Cu") return IM_COL32(255, 49, 58, 255);
        if (name == "B.Cu") return IM_COL32(48, 109, 255, 255);
        constexpr ImU32 inner[] = {IM_COL32(255, 213, 0, 255), IM_COL32(0, 230, 220, 255),
                                   IM_COL32(253, 69, 255, 255), IM_COL32(55, 240, 88, 255)};
        return inner[index % std::size(inner)];
    }
    if (preset == KeymapPreset::KiCad10) {
        if (name == "F.Cu") return IM_COL32(200, 52, 52, 255);
        if (name == "B.Cu") return IM_COL32(77, 127, 196, 255);
        return IM_COL32(124, 190, 124, 255);
    }
    return classic;
}

// Keep document titles, transient dialogs and per-project tables out of the saved layout.
std::string GuiDesktop::layout_settings(std::string_view ini) {
    std::istringstream input{std::string(ini)};
    std::string result;
    bool keep = false;
    for (std::string line; std::getline(input, line);) {
        if (line.starts_with("[")) {
            keep = line == "[Docking][Data]";
            for (auto pane : panes) keep |= line == std::string("[Window][") + pane + "]";
        }
        if (keep) result += line + "\n";
    }
    return result;
}

void GuiApp::enable_desktop() {
    desktop_.enabled = true;
    show_local_board();
    auto preset = KeymapPreset::AltiumTwoKeyChords;
    for (int i = 0; i < IM_ARRAYSIZE(GuiDesktop::presets); ++i)
        if (prefs_.desktop_preset == GuiDesktop::presets[i]) preset = static_cast<KeymapPreset>(i);
    keymap_.select(preset);
    const auto ini = GuiDesktop::layout_settings(prefs_.desktop_layout);
    if (!ini.empty()) ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
}

void GuiApp::save_desktop() {
    ImGui::GetIO().WantSaveIniSettings = false;
    if (!desktop_.enabled || !persist_prefs_) return;
    prefs_.desktop_layout = GuiDesktop::layout_settings(ImGui::SaveIniSettingsToMemory());
    prefs_.desktop_preset = GuiDesktop::presets[static_cast<int>(keymap_.preset())];
    save_prefs_if_enabled();
}

void GuiDesktop::dock(ImGuiID id, ImVec2 size) {
    if (layout == Layout::Restore && ImGui::DockBuilderGetNode(id)) return;
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(id, size);
    auto center = id;
    const auto left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, .20f, nullptr, &center);
    const auto right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, .29f, nullptr, &center);
    auto sheet = center;
    if (layout == Layout::Split)
        sheet = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, .5f, nullptr, &center);
    ImGui::DockBuilderDockWindow("Explorer", left);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderDockWindow("2D PCB", center);
    ImGui::DockBuilderDockWindow("Schematic", sheet);
    ImGui::DockBuilderDockWindow("3D", center);
    ImGui::DockBuilderFinish(id);
    layout = Layout::Restore;
    if (!focus) focus = "2D PCB";
    ImGui::MarkIniSettingsDirty();
}

void GuiApp::open_desktop_file(const fs::path& path) {
    try {
        if (!project_files::local(path) || !fs::is_regular_file(path))
            throw std::invalid_argument("Select a local file without links.");
        const auto ext = path.extension();
        if (ext == ".kicad_pro") {
            desktop_.add_project(path);
            desktop_.focus = "Explorer";
        } else if (ext == ".kicad_dru") {
            if (fs::file_size(path) > 1024 * 1024) throw std::runtime_error("Rules exceed 1 MiB.");
            std::ifstream input(path);
            if (!input) throw std::runtime_error("Cannot open rules.");
            std::ostringstream text;
            text << input.rdbuf();
            if (input.bad()) throw std::runtime_error("Cannot read rules.");
            desktop_.rules = gui_path_text(path) + "\n" + text.str();
            desktop_.focus = "Inspector";
            desktop_.show_rules = true;
        } else if (ext == ".kicad_sch") {
            schematic_.open_file(path);
            desktop_.focus = "Schematic";
        } else if (ext == ".kicad_pcb" || ext == ".hr") {
            if (document_.dirty() || document_.preview() || schematic_.dirty() || sheet().pending() ||
                rule_check_.valid() || runner_.is_running())
                throw std::logic_error("Finish the edits and checks before you change boards.");
            document_action([&] { document_.open(path); }, true);
            if (!document_error_.empty()) throw std::runtime_error(document_error_);
            board_path_input_ = gui_path_text(document_.path());
            desktop_.rules.clear();
            desktop_.focus = "2D PCB";
        } else throw std::invalid_argument("Unsupported document type.");
        show_local_board();
        desktop_.message.clear();
    } catch (const std::exception& error) {
        desktop_.message = error.what();
    }
}

void GuiApp::desktop_projects() {
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##FilterProjects", "Search projects and files", &desktop_.query);
    if (ImGui::Button("Add project")) {
        std::string path;
        if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Add project", "KiCad project (*.kicad_pro)", "", path))
            open_desktop_file(gui_path(path));
    }
    bool found = false;
    for (const auto& project : desktop_.projects) {
        if (!project.matches(desktop_.query)) continue;
        found = true;
        ImGui::PushID(gui_path_text(project.file).c_str());
        const bool search = !desktop_.query.empty();
        if (search) ImGui::SetNextItemOpen(true);
        if (ImGui::TreeNodeEx("Project", ImGuiTreeNodeFlags_DefaultOpen, "%s", gui_path_text(project.file.filename()).c_str())) {
            ImGui::TextWrapped("%s", gui_path_text(project.file.parent_path()).c_str());
            for (bool settings : {false, true}) {
                if (search) ImGui::SetNextItemOpen(true);
                if (!ImGui::TreeNodeEx(settings ? "Settings" : "Source Documents", ImGuiTreeNodeFlags_DefaultOpen)) continue;
                for (const auto& e : project.files) {
                    if (settings != (e.kind == ProjectFileKind::Rules) || !project.matches(desktop_.query, &e)) continue;
                    const auto path = project.file.parent_path() / e.relative_path;
                    if (ImGui::Selectable(gui_generic_path(e.relative_path).c_str(),
                                          path == document_.path() || path == sheet().path()))
                        open_desktop_file(path);
                }
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (!found) ImGui::TextDisabled(desktop_.projects.empty() ? "No projects open" : "No matches");
}

void GuiApp::desktop_menu() {
    if (!ImGui::BeginMainMenuBar()) return;
    const auto command = [&](const char* label, const char* id) {
        std::string keys;
        for (const auto& key : keymap_.bindings().at(id)) {
            if (!keys.empty()) keys += ' ';
            keys += key;
        }
        if (ImGui::MenuItem(label, keys.c_str())) run_keymap_command(id);
    };
    const auto& menu = GuiDesktop::menus;
    if (ImGui::BeginMenu(menu[0])) {
        if (ImGui::MenuItem("Open project or document...")) {
            std::string path;
            if (gui_pick_path_dialog(GuiDialogMode::OpenFile, "Open project or document",
                    "KiCad (*.kicad_pro;*.kicad_pcb;*.kicad_sch;*.kicad_dru;*.hr)", "", path))
                open_desktop_file(gui_path(path));
        }
        ImGui::BeginDisabled(document_.path().empty() || document_.preview() || document_.view_only());
        command("Save board", "save");
        command("Save board as...", "save-as");
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[1])) {
        command("Undo board edit", "undo");
        command("Redo board edit", "redo");
        command("Copy search result", "copy");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[2])) {
        for (auto pane : GuiDesktop::panes) {
            if (ImGui::MenuItem(pane)) {
                show_local_board();
                desktop_.focus = pane;
            }
        }
        if (ImGui::MenuItem("Split view")) {
            show_local_board();
            desktop_.layout = GuiDesktop::Layout::Split;
        }
        if (ImGui::MenuItem("Reset layout")) {
            show_local_board();
            desktop_.layout = GuiDesktop::Layout::Tabs;
        }
        command("Fit board", "fit");
        command("Toggle grid", "grid");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[3])) {
        command("Component", "part");
        command("Via", "via");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[4])) {
        command("Track", "route");
        command("Routing options", "ripup");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[5])) {
        command("Design rules", "rules");
        command("Check rules", "drc");
        if (ImGui::MenuItem("Constraint Matrix", nullptr, false, !document_.path().empty()))
            matrix_.open(MatrixView::PCB);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[6])) {
        if (ImGui::MenuItem("Quick Start")) app_mode_ = GuiAppMode::QuickStart;
        if (ImGui::MenuItem("All Options")) show_options();
        if (ImGui::MenuItem("Studio Render")) open_studio();
        command("Command palette", "palette");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[7])) {
        ImGui::TextDisabled("Preset (replaces custom bindings)");
        for (int i = 0; i < IM_ARRAYSIZE(GuiDesktop::presets); ++i) {
            const auto preset = static_cast<KeymapPreset>(i);
            if (ImGui::MenuItem(GuiDesktop::presets[i], nullptr, keymap_.preset() == preset)) {
                keymap_.select(preset);
                keymap_message_.clear();
                ImGui::MarkIniSettingsDirty();
            }
        }
        render_keymap_settings();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(menu[8])) {
        if (ImGui::MenuItem("Setup and tutorials")) open_setup_wizard();
        ImGui::TextUnformatted("Drag a tab to detach it. Drop it on a dock target to attach it.");
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void GuiApp::desktop_list(bool nets) {
    if (document_.path().empty()) {
        ImGui::TextDisabled("Open a board.");
        return;
    }
    if (!nets) {
        render_board_search();
        return;
    }
    const auto& list = pcb_.board().nets;
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(list.size()));
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const auto& net = list[i].name;
            ImGui::PushID(i);
            if (ImGui::Selectable(net.empty() ? "(none)" : net.c_str()) && !net.empty()) {
                board_query_ = "net:" + net;
                BoardSearchQuery query;
                query.text = board_query_;
                board_search_.search(std::move(query));
                desktop_.focus = "2D PCB";
            }
            ImGui::PopID();
        }
    }
}

void GuiApp::desktop_explorer() {
    if (!desktop_.message.empty()) ImGui::TextWrapped("%s", desktop_.message.c_str());
    if (!ImGui::BeginTabBar("Navigator", ImGuiTabBarFlags_FittingPolicyScroll)) return;
    if (ImGui::BeginTabItem("Projects")) {
        desktop_projects();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Messages")) {
        ImGui::TextWrapped("%s", runner_.snapshot().status_detail.c_str());
        ImGui::TextWrapped("%s", route_status_.c_str());
        ImGui::TextWrapped("%s", document_error_.c_str());
        ImGui::EndTabItem();
    }
    for (bool nets : {true, false}) {
        if (ImGui::BeginTabItem(nets ? "Nets" : "Objects")) {
            desktop_list(nets);
            ImGui::EndTabItem();
        }
    }
    ImGui::EndTabBar();
}

void GuiApp::desktop_inspector() {
    if (ImGui::Button("Panels")) ImGui::OpenPopup("Panel drawer");
    if (ImGui::BeginPopup("Panel drawer")) {
        for (auto pane : GuiDesktop::panes) if (ImGui::MenuItem(pane)) desktop_.focus = pane;
        if (ImGui::MenuItem("Split view")) desktop_.layout = GuiDesktop::Layout::Split;
        if (ImGui::MenuItem("Reset layout")) desktop_.layout = GuiDesktop::Layout::Tabs;
        ImGui::EndPopup();
    }
    if (!document_.path().empty()) {
        ImGui::SameLine();
        ImGui::TextWrapped("%s%s", gui_path_text(document_.path().filename()).c_str(), document_.dirty() ? " *" : "");
    }
    if (!document_error_.empty()) ImGui::TextWrapped("%s", document_error_.c_str());
    if (ImGui::CollapsingHeader("Document")) render_document();
    if (ImGui::CollapsingHeader("Selection Filter", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {2, 3});
        if (ImGui::BeginTable("Kinds", 3)) {
            for (int i = 1; i < IM_ARRAYSIZE(GuiDesktop::kinds); ++i) {
                ImGui::TableNextColumn();
                const auto bit = 1u << i;
                const auto color = (desktop_.filter & bit) ? ImGuiCol_HeaderActive : ImGuiCol_FrameBg;
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(color));
                if (ImGui::Button(GuiDesktop::kinds[i], {-1, 0})) desktop_.filter ^= bit;
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
    }
    const float em = ImGui::GetFontSize();
    if (ImGui::CollapsingHeader("Properties", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (desktop_.sheet_properties) {
            ImGui::BeginChild("Sheet properties", {0, 14 * em}, ImGuiChildFlags_Borders);
            schematic_.dock_properties();
            ImGui::EndChild();
        } else render_inspector(0, 12 * em);
    }
    if (ImGui::CollapsingHeader("Board Information", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto b = GuiDesktop::information(pcb_);
        ImGui::TextWrapped("%zu layers, %zu nets, %zu components, %zu pads, %zu tracks, %zu vias, %zu polygons",
                           b.layers, b.nets, b.components, b.pads, b.tracks, b.vias, b.polygons);
    }
    if (ImGui::CollapsingHeader("View Configuration")) render_layers(0, 13 * em);
    if (ImGui::CollapsingHeader("3D Exploded Stackup")) {
        auto& exp = quick_view_.exploded_3d;
        float explode_pct = static_cast<float>(exp.current_explode_t() * 100.0);
        if (ImGui::SliderFloat("Explode##Insp3D", &explode_pct, 0.0f, 100.0f, "%.0f%%")) {
            exp.set_explode_factor(static_cast<double>(explode_pct) * 0.01);
            desktop_.focus = "3D";
        }
        ImGui::BeginDisabled(exp.config.reduced_motion);
        if (ImGui::Button(exp.config.turntable_playing ? "Pause Turntable##Insp" : "Play Turntable##Insp")) {
            exp.set_turntable_playing(!exp.config.turntable_playing, &quick_view_.cam3d);
            desktop_.focus = "3D";
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(exp.config.explode_cycle ? "Stop Cycle##Insp" : "Explode Cycle##Insp")) {
            exp.set_explode_cycle(!exp.config.explode_cycle);
            desktop_.focus = "3D";
        }
        float rpm_val = static_cast<float>(exp.config.rpm);
        if (ImGui::SliderFloat("RPM##Insp3D", &rpm_val, 1.0f, 30.0f, "%.1f RPM")) {
            exp.config.rpm = std::clamp(static_cast<double>(rpm_val), 0.5, 60.0);
        }
        ImGui::Checkbox("Layer Labels##Insp3D", &exp.config.show_layer_labels);
        bool reduced = exp.config.reduced_motion;
        if (ImGui::Checkbox("Reduced Motion##Insp3D", &reduced)) {
            exp.set_reduced_motion(reduced, &quick_view_.cam3d);
        }
    }
    for (bool nets : {true, false}) {
        if (!ImGui::CollapsingHeader(nets ? "Nets" : "Objects")) continue;
        ImGui::BeginChild(nets ? "Net list" : "Object list", {0, 14 * em});
        desktop_list(nets);
        ImGui::EndChild();
    }
    if (std::exchange(desktop_.show_rules, false)) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader("Rules & Violations")) {
        if (!desktop_.rules.empty()) ImGui::TextWrapped("%s", desktop_.rules.c_str());
        render_rules();
    }
    if (ImGui::CollapsingHeader("Polygons")) {
        for (const auto& zone : pcb_.board().zones) {
            std::string layers;
            for (const auto& layer : zone.layers) layers += " " + layer;
            ImGui::TextWrapped("%s  %s  %s", zone.name.c_str(), zone.net_name.c_str(), layers.c_str());
        }
    }
    if (ImGui::CollapsingHeader("Components")) {
        for (const auto& part : pcb_.board().footprints)
            ImGui::TextWrapped("%s  %s  %s", part.reference.c_str(), part.value.c_str(), part.layer.c_str());
    }
}

void GuiApp::desktop_windows() {
    const auto id = ImGui::GetID("HyperRoute workspace");
    desktop_.dock(id, ImGui::GetContentRegionAvail());
    ImGui::DockSpace(id);
    const auto focus = std::exchange(desktop_.focus, nullptr);
    const auto begin = [&](const char* name) {
        if (focus && std::string_view(focus) == name) ImGui::SetNextWindowFocus();
        return ImGui::Begin(name);
    };
    if (begin("Explorer")) desktop_explorer();
    ImGui::End();
    if (begin("2D PCB")) {
        tdr_.sync(pcb_, document_.revision(), state_.value("tdr_net").str_val, state_.value("xsignals").str_val);
        const auto size = ImGui::GetContentRegionAvail();
        render_canvas(std::max(1.f, size.x), std::max(1.f, size.y));
    }
    ImGui::End();
    if (focus && std::string_view(focus) == "Schematic") ImGui::SetNextWindowFocus();
    schematic_.render(tokens_, true);
    if (begin("3D")) {
        if (document_.path().empty() || !quick_view_.scene.loaded ||
            quick_view_.scene.board_sha256 != pcb_.board_hash()) {
            ImGui::TextWrapped("Open a board to see the 3D view.");
        } else {
            const auto size = ImGui::GetContentRegionAvail();
            GuiQuickCallbacks cb;
            cb.pcb = &pcb_;
            cb.lasso = &local_ai_.lasso();
            gui_render_3d_pane(quick_view_, cb, tokens_, fonts_, ui_scale(),
                               std::max(1.f, size.x), std::max(1.f, size.y));
            quick_view_.needs_fit = false;
        }
    }
    ImGui::End();
    // Retain the last document context while a property field has keyboard focus.
    const auto* nav = ImGui::GetCurrentContext()->NavWindow;
    if (nav && nav->RootWindow) {
        const std::string_view name = nav->RootWindow->Name;
        if (name == "Schematic") desktop_.sheet_properties = true;
        if (name == "2D PCB" || name == "3D") desktop_.sheet_properties = false;
    }
    if (begin("Inspector")) desktop_inspector();
    ImGui::End();
}

} // namespace kr
