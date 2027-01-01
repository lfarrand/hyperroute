// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_app.hpp"
#include "gui_dialogs.hpp"
#include "imgui_internal.h"

#include <stdexcept>

namespace kr {
namespace {
std::string stroke_name(ImGuiKey key, int mods, bool mac) {
    if (key == ImGuiKey_Escape) return "Esc";
    // ImGui swaps the two modifier bits on entry on macOS. JSON names physical keys.
    std::string stroke;
    if (mods & (mac ? ImGuiMod_Super : ImGuiMod_Ctrl)) stroke += "Ctrl+";
    if (mods & (mac ? ImGuiMod_Ctrl : ImGuiMod_Super)) stroke += "Cmd+";
    if (mods & ImGuiMod_Alt) stroke += "Alt+";
    if (mods & ImGuiMod_Shift) stroke += "Shift+";
    return stroke + ImGui::GetKeyName(key);
}

void draw_hints(Keymap& map, std::uint64_t now) {
    const auto hints = map.hints(now);
    if (hints.empty()) return;
    std::string text(map.prefix(now));
    text += "    Esc to cancel";
    for (const auto& hint : hints) text += "\n" + hint.key + "    " + hint.label;

    // The foreground list is visible on the first frame and owns no input.
    const auto* vp = ImGui::GetMainViewport();
    auto* draw = ImGui::GetForegroundDrawList();
    const auto size = ImGui::CalcTextSize(text.c_str());
    const float pad = ImGui::GetFontSize() * 0.75f;
    const ImVec2 lo{vp->WorkPos.x + pad, vp->WorkPos.y + vp->WorkSize.y - size.y - 3 * pad};
    const ImVec2 hi{lo.x + size.x + 2 * pad, lo.y + size.y + 2 * pad};
    draw->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_PopupBg), pad * 0.5f);
    draw->AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Border), pad * 0.5f);
    draw->AddText({lo.x + pad, lo.y + pad}, ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
}
} // namespace

void GuiApp::render_keymap_settings() {
    if (ImGui::Button("Keyboard shortcuts...")) ImGui::OpenPopup("Keyboard shortcuts");
    if (!ImGui::BeginPopup("Keyboard shortcuts")) return;
    const auto& names = GuiDesktop::presets;
    int preset = static_cast<int>(keymap_.preset());
    ImGui::TextUnformatted("Switching presets clears custom bindings.");
    if (ImGui::Combo("Preset", &preset, names, IM_ARRAYSIZE(names))) {
        keymap_.select(static_cast<KeymapPreset>(preset));
        keymap_message_.clear();
    }
    int timeout = static_cast<int>(keymap_.timeout());
    if (ImGui::SliderInt("Timeout", &timeout, 100, 5000, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        keymap_.set_timeout(timeout);

    if (ImGui::Button("Import JSON from clipboard")) {
        const auto* json = ImGui::GetClipboardText();
        try {
            keymap_.import_json(json ? json : "");
            keymap_message_ = "Applied custom bindings.";
        } catch (const std::invalid_argument& error) {
            keymap_message_ = error.what();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy JSON")) {
        ImGui::SetClipboardText(keymap_.export_json().c_str());
        keymap_message_ = "Copied custom bindings.";
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 29);
    ImGui::TextUnformatted(keymap_message_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::SeparatorText("Command and active keys");
    ImGui::BeginChild("Bindings", {0, ImGui::GetTextLineHeightWithSpacing() * 9});
    for (const auto& [id, keys] : keymap_.bindings()) {
        std::string line = id + "   ";
        for (const auto& key : keys) line += " " + key;
        if (keys.empty()) line += "(off)";
        ImGui::TextWrapped("%s", line.c_str());
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}

bool GuiApp::keymap_blocked() const {
    return commands_.open() || schematic_.commands.open() ||
           ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() ||
           ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || ImGui::GetIO().AppFocusLost;
}

void GuiApp::render_keymap(bool blocked) {
    const auto& io = ImGui::GetIO();
    int mods = previous_mods_;
    previous_mods_ = io.KeyMods;
    // Check both sides of widget submission. A field can gain or lose focus this frame.
    const auto* nav = ImGui::GetCurrentContext()->NavWindow;
    const bool sheet_focus = nav && nav->RootWindow &&
        (std::string_view(nav->RootWindow->Name) == "Schematic" ||
         std::string_view(nav->RootWindow->Name) == "Schematic Editor");
    if (blocked || keymap_blocked() || (desktop_.enabled && sheet_focus)) {
        keymap_.cancel();
        return;
    }
    const auto now = static_cast<std::uint64_t>(ImGui::GetTime() * 1000);
    // Preserve the order of fast sequences delivered in one frame.
    for (const auto& event : ImGui::GetCurrentContext()->InputEventsTrail) {
        if (event.Type != ImGuiInputEventType_Key) continue;
        const auto key = event.Key.Key;
        if (key & ImGuiMod_Mask_) {
            mods = event.Key.Down ? mods | key : mods & ~key;
            continue;
        }
        if (!event.Key.Down || key < ImGuiKey_Tab || key > ImGuiKey_Oem102 ||
            (key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_RightSuper)) continue;
        const auto stroke = stroke_name(key, mods, io.ConfigMacOSXBehaviors);
        const auto result = keymap_.press(stroke, now);
        if (!result.command_id.empty()) run_keymap_command(result.command_id);
        if (result.consumed || (mods != ImGuiMod_Ctrl && !(io.ConfigMacOSXBehaviors && mods == ImGuiMod_Super)))
            continue;
        if (key == ImGuiKey_F) {
            app_mode_ = GuiAppMode::AllOptions;
            if (desktop_.enabled) board_view_ = false;
            focus_search_next_frame_ = true;
        } else if (key == ImGuiKey_0) reset_ui_zoom(true);
        else if (key == ImGuiKey_K && io.ConfigMacOSXBehaviors && mods == ImGuiMod_Super &&
                 keymap_.bindings().at("palette") == std::vector<std::string>{"Cmd+K"})
            local_ai_.toggle();
    }
    draw_hints(keymap_, now);
}

void GuiApp::run_keymap_command(std::string_view command) {
    if (desktop_.enabled && (command == "route" || command == "via")) {
        show_local_board();
        desktop_.focus = "2D PCB";
        if (document_.path().empty() || document_.preview() || document_.view_only()) return;
        document_.activate(command == "route" ? GuiPcbTool::Route : GuiPcbTool::Via);
        sync_tool_layer();
        routing_ = command == "route";
        trunk_mode_ = false;
        route_.reset();
        route_request_.corners.clear();
        return;
    }
    if (desktop_.enabled && command == "grid" && board_view_ && app_mode_ == GuiAppMode::AllOptions) {
        desktop_.grid = !desktop_.grid;
        return;
    }
    if (command == "palette") local_ai_.toggle();
    else if (command == "fit") {
        if (!quick_view_.scene.loaded && document_.path().empty()) reset_ui_zoom(true);
        else {
            pcb_.fit();
            quick_view_.needs_fit = true;
        }
    } else if (command == "grid") {
        quick_view_.show_grid = !quick_view_.show_grid;
        app_mode_ = GuiAppMode::QuickStart;
    } else if (command == "part" || command == "move") open_fast_placement();
    else if (command == "ratsnest") {
        app_mode_ = GuiAppMode::QuickStart;
        quick_view_.split_mode = GuiQuickSplitMode::Xray;
    } else if (command == "clear") {
        xray().error.clear();
        quick_view_.preview_error.clear();
        document_error_.clear();
    } else if (command == "copy-cli") {
        const auto bin = router_binary_.empty() ? "hyperroute" : gui_path_text(gui_path(router_binary_).filename());
        ImGui::SetClipboardText(gui_format_cli_command(bin, gui_build_cli_args(state_), shell_style_).c_str());
    } else if (command == "copy" || command == "delete") {
        if (command == "copy" && board_hit_) ImGui::SetClipboardText(board_hit_->object_key.c_str());
        else {
            toast_message_ = command == "copy" ? "Select a board search result." : "The board viewer cannot delete copper.";
            toast_until_time_ = ImGui::GetTime() + 3;
        }
    } else if (command == "undo" || command == "redo" || command == "save" || command == "save-as") {
        app_mode_ = GuiAppMode::AllOptions;
        board_view_ = true;
        if (document_.path().empty() || document_.preview()) return;
        if (command == "undo" && document_.can_undo()) document_action([&] { document_.undo(); });
        if (command == "redo" && document_.can_redo()) document_action([&] { document_.redo(); });
        if (command == "save") document_action([&] { document_.save(); });
        if (command == "save-as") {
            std::string path;
            if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Save board as", "Board (*.kicad_pcb;*.hr)",
                                     board_path_input_, path))
                document_action([&] { document_.save_as(gui_path(path)); });
        }
    } else {
        // Enter the corresponding tool. Never start a router or write fabrication files on a key press.
        app_mode_ = GuiAppMode::AllOptions;
        board_view_ = modified_only_ = false;
        show_advanced_ = true;
        active_category_ = GuiCategory::RoutingSearch;
        search_query_.clear();
        if (command == "via") search_query_ = "via";
        if (command == "rules") search_query_ = "clearance";
        if (command == "ripup") search_query_ = "reroute";
        if (command == "drc") active_category_ = GuiCategory::AuditsSignoff;
        if (command == "export-gerber") active_category_ = GuiCategory::FabAssembly;
    }
}
} // namespace kr
