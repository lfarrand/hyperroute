// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_menus.hpp"

#include "kr/gui_document.hpp"
#include "kr/gui_options.hpp"

#include <algorithm>
#include <utility>

namespace kr {

MenuKey primary_key(ShellHost host, std::string key, bool shift) {
    const bool mac = host == ShellHost::AppKitSwiftUI;
    return {std::move(key), !mac, false, shift, mac};
}

std::string shortcut_text(ShellHost host, const MenuKey& key, bool glyphs) {
    const bool mac = host == ShellHost::AppKitSwiftUI;
    const bool symbols = mac && glyphs;
    std::string result;
    if (key.control) result += symbols ? "⌃" : "Ctrl+";
    if (key.option) result += symbols ? "⌥" : mac ? "Option+" : "Alt+";
    if (key.shift) result += symbols ? "⇧" : "Shift+";
    if (key.command) result += symbols ? "⌘" : "Cmd+";
    return result + key.key;
}

NativeMenuBar native_menus(ShellHost host, const NativeShell& shell, int content_width,
                           const GuiDocument& document, const NativeMenuState& state) {
    NativeMenuBar bar{host, {}};
    const bool mac = bar.global();
    const bool loaded = !document.path().empty();
    const bool preview = document.preview() != nullptr;
    const bool editable = loaded && !preview;
    const auto split = shell.layout(content_width);
    const bool fits = content_width >= NativeShell::min_canvas + NativeShell::min_side + ShellSplit::divider;
    const auto primary = [host](std::string key, bool shift = false) {
        return primary_key(host, std::move(key), shift);
    };
    const auto menu = [&](std::string title) {
        bar.menus.push_back({std::move(title), {}});
    };
    const auto add = [&](std::string id, std::string label, bool enabled = true,
                         std::optional<ShellAction> action = {}) -> MenuItem& {
        return bar.menus.back().items.emplace_back(MenuItem{
            std::move(id), std::move(label), enabled, false, action, {}});
    };
    const auto dialog = [&](std::string id, std::string label, bool enabled = true) -> MenuItem& {
        auto& item = add(std::move(id), label + "...", enabled);
        item.dialog = true;
        return item;
    };
    const auto settings = [&] { dialog("settings", "Settings").keys = {primary(",")}; };
    const auto toggle = [](bool visible, const std::string& name) {
        return (visible ? "Hide " : "Show ") + name;
    };

    if (mac) {
        menu("HyperRoute");
        add("about", "About HyperRoute");
        settings();
        add("quit", "Quit HyperRoute").keys = {primary("Q")};
    }

    menu("File");
    dialog("open", "Open", !preview && !document.dirty()).keys = {primary("O")};
    add("document", "Local Board", true, ShellAction::Document);
    add("save", "Save", editable).keys = {primary("S")};
    dialog("save-as", "Save As", editable).keys = {primary("S", true)};
    add("reload", document.dirty() ? "Discard Edits and Reload" : "Reload", editable);
    dialog("import-cli", "Import CLI");
    dialog("load-preset", "Load Preset");
    dialog("save-preset", "Save Preset");
    dialog("export-gerber", "Export Gerber", editable);
    add("close", "Close").keys = {primary("W")};
    if (!mac) {
        auto& quit = add("quit", "Quit HyperRoute");
        quit.system_key = host == ShellHost::WinUI3Win32;
        quit.keys = {quit.system_key ? MenuKey{"F4", false, true} : primary("Q")};
    }

    menu("Edit");
    const auto history = [&](std::string id, std::string label, bool available,
                             const std::string& action) -> MenuItem& {
        if (editable && available && !action.empty()) {
            label += " " + action;
            while (label.ends_with("...")) label.resize(label.size() - 3);
        }
        return add(std::move(id), std::move(label), editable && available);
    };
    history("undo", "Undo", document.can_undo(), state.undo_action).keys = {primary("Z")};
    auto& redo = history("redo", "Redo", document.can_redo(), state.redo_action);
    if (host == ShellHost::WinUI3Win32) redo.keys.push_back(primary("Y"));
    redo.keys.push_back(primary("Z", true));
    add("find", "Find").keys = {primary("F")};
    add("palette", "Command Palette", true, ShellAction::Search).keys = {primary("K")};
    add("copy-cli", "Copy CLI");
    add("reset", "Reset Options");
    add("preview", "Preview Edit", editable);
    add("accept", "Accept Preview", preview);
    auto& cancel = add("cancel", "Cancel", preview || state.running);
    cancel.keys = {MenuKey{"Esc"}};
    if (mac) cancel.keys.push_back(primary("."));
    if (!mac) settings();

    menu("View");
    add("sidebar", toggle(split.sidebar != 0, "Sidebar"), fits, ShellAction::Sidebar).keys =
        {mac ? MenuKey{"S", true, false, false, true} : primary("B", true)};
    add("inspector", toggle(split.inspector != 0, "Inspector"), fits, ShellAction::Inspector).keys =
        {mac ? MenuKey{"I", false, true, false, true} : primary("I", true)};
    add("drawer", toggle(state.drawer, "Utility Drawer")).keys = {primary("J")};
    add("status", toggle(state.status, "Status"), true, ShellAction::Status);
    add("navigate", "Navigate", true, ShellAction::Navigate);
    add("canvas-tools", "Canvas Tools", loaded, ShellAction::CanvasTools);
    add("zoom-in", "Zoom In", loaded).keys = {primary("+")};
    add("zoom-out", "Zoom Out", loaded).keys = {primary("-")};
    add("fit", "Zoom to Fit", loaded).keys = {primary("0")};
    add("workspace", state.board_view ? "Show Options" : "Show Local Board");
    add("advanced", toggle(state.advanced, "Advanced Options"));
    add("modified", state.modified_only ? "Show All Options" : "Show Modified Options Only");
    add("appearance", "Appearance", true, ShellAction::Appearance);
    add("system", "Use System Appearance");
    add("light", "Use Light Appearance");
    add("dark", "Use Dark Appearance");
    add("more", "More Tools", true, ShellAction::More);
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
        const auto& layer = state.layers[i];
        add("layer." + std::to_string(i), toggle(layer.visible, layer.name), loaded);
        add("select-layer." + std::to_string(i), "Select " + layer.name, loaded);
    }
    for (std::size_t i = 0; i < kGuiCategoryCount; ++i)
        add("category." + std::to_string(i), gui_category_label(static_cast<GuiCategory>(i)));

    menu("Route");
    add("run", state.running ? "Stop HyperRoute" : "Run HyperRoute",
        state.running || state.can_run, ShellAction::Run);
    dialog("locate", "Locate HyperRoute");
    for (const auto& preset : gui_presets()) add("preset." + preset.id, "Apply " + preset.title);

    menu("Place");
    add("place", "Place Components", editable);
    menu("Inspect");
    add("checks", "Run Checks", editable);
    add("report", "Open HTML", state.html_ready);
    add("live", state.live_connected ? "Open Live UI" : "Live 3D", state.live_ready || state.live_connected);
    add("clear-log", "Clear Log");

    menu("Window");
    add("next-pane", "Next Pane").keys = {MenuKey{"F6", mac}};
    add("previous-pane", "Previous Pane").keys = {MenuKey{"F6", mac, false, true}};
    menu("Help");
    bar.menus.back().help_search = mac;
    add("help", "HyperRoute Help");
    if (!mac) add("about", "About HyperRoute");
    return bar;
}

std::optional<std::string> NativeMenuBar::command(const MenuKey& key) const {
    for (const auto& menu : menus)
        for (const auto& item : menu.items)
            if (item.enabled && !item.system_key && std::ranges::find(item.keys, key) != item.keys.end())
                return item.id;
    return std::nullopt;
}

namespace {
// Fold ASCII only. Keep the same order in every locale.
std::string fold(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!result.empty() && result.back() != ' ') result += ' ';
        } else {
            result += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    if (result.ends_with(' ')) result.pop_back();
    return result;
}
} // namespace

std::vector<MenuMatch> NativeMenuBar::search(std::string_view query) const {
    const auto term = fold(query);
    std::vector<std::pair<int, MenuMatch>> matches;
    for (const auto& menu : menus) {
        for (const auto& item : menu.items) {
            auto label = fold(item.label);
            if (item.dialog && label.ends_with("...")) label.resize(label.size() - 3);
            std::string shortcut;
            std::string keys;
            for (const auto& key : item.keys) {
                const auto display = shortcut_text(host, key);
                if (shortcut.empty()) shortcut = display;
                keys += " " + display + " " + shortcut_text(host, key, false);
            }
            int rank = 0;
            if (!term.empty() && term != label) {
                if (label.starts_with(term)) rank = 1;
                else if (label.find(" " + term) != std::string::npos) rank = 2;
                else if (label.find(term) != std::string::npos) rank = 3;
                else if (fold(menu.title + " " + label + keys).find(term) != std::string::npos ||
                         fold(menu.title + " > " + item.label).find(term) != std::string::npos) rank = 4;
                else continue;
            }
            matches.push_back({rank, {item.id, item.label, menu.title, menu.title + " > " + item.label,
                                      shortcut, item.enabled}});
        }
    }
    // Keep menu order for equal ranks. Disabled commands keep their place.
    std::stable_sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::vector<MenuMatch> result;
    result.reserve(matches.size());
    for (auto& match : matches) result.push_back(std::move(match.second));
    return result;
}

// Prefix each field with its byte count. Action and layer names can contain separators.
std::string NativeMenuBar::serialize() const {
    std::string out = "menus-v1:";
    const auto field = [&](const std::string& value) {
        out += std::to_string(value.size()) + ":" + value;
    };
    field(std::to_string(static_cast<int>(host)));
    for (const auto& menu : menus) {
        field(menu.title);
        field(std::to_string(menu.help_search));
        field(std::to_string(menu.items.size()));
        for (const auto& item : menu.items) {
            field(item.id);
            field(item.label);
            field(std::to_string(item.enabled));
            field(std::to_string(item.dialog));
            field(std::to_string(item.system_key));
            field(item.toolbar ? std::to_string(static_cast<int>(*item.toolbar)) : "");
            field(std::to_string(item.keys.size()));
            for (const auto& key : item.keys) field(shortcut_text(host, key, false));
        }
    }
    return out;
}

} // namespace kr
