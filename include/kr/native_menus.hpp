// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/native_shell.hpp"

#include <vector>

namespace kr {

// The host supplies the logical key after it applies the keyboard layout.
struct MenuKey {
    std::string key;
    bool control = false, option = false, shift = false, command = false;
    bool operator==(const MenuKey&) const = default;
};

MenuKey primary_key(ShellHost host, std::string key, bool shift = false);
std::string shortcut_text(ShellHost host, const MenuKey& key, bool glyphs = true);

struct MenuItem {
    std::string id;
    std::string label;
    bool enabled = true;
    bool dialog = false;
    std::optional<ShellAction> toolbar;
    std::vector<MenuKey> keys;
    // Show the OS shortcut but do not register a handler for it.
    bool system_key = false;
};

struct NativeMenu {
    std::string title;
    std::vector<MenuItem> items;
    bool help_search = false;
};

struct MenuMatch {
    std::string id, label, category, path, shortcut;
    bool enabled;
    bool operator==(const MenuMatch&) const = default;
};

struct NativeMenuBar {
    ShellHost host;
    std::vector<NativeMenu> menus;
    bool global() const { return host == ShellHost::AppKitSwiftUI; }
    // Call only for keys that the focused control did not use.
    std::optional<std::string> command(const MenuKey& key) const;
    // Use the same search for the command palette and the Help menu.
    std::vector<MenuMatch> search(std::string_view query) const;
    std::string serialize() const;
};

struct MenuLayer {
    std::string name;
    bool visible;
};

// The host supplies the action names because the document stores revisions only.
struct NativeMenuState {
    std::string undo_action, redo_action;
    bool running = false, can_run = true, html_ready = false;
    bool live_ready = false, live_connected = false;
    bool advanced = false, modified_only = false, board_view = false;
    bool status = true, drawer = false;
    std::vector<MenuLayer> layers;
};

NativeMenuBar native_menus(ShellHost host, const NativeShell& shell, int content_width,
                           const GuiDocument& document, const NativeMenuState& state = {});

} // namespace kr
