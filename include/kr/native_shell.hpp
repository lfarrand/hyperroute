// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kr {

class GuiDocument;
class GuiOptionState;
struct GuiThemeTokens;

enum class ShellHost { AppKitSwiftUI, WinUI3Win32, Qt6 };
enum class ShellPane { Sidebar, Inspector };
enum class ToolbarZone { Leading, Center, Trailing };
enum class ShellAction { Sidebar, Navigate, Document, CanvasTools, Inspector, Search, Run, Status, Appearance, More };

struct ToolbarItem {
    ShellAction action;
    ToolbarZone zone;
    std::string_view menu;
    std::optional<ShellPane> pane() const {
        if (action == ShellAction::Sidebar) return ShellPane::Sidebar;
        if (action == ShellAction::Inspector) return ShellPane::Inspector;
        return std::nullopt;
    }
    bool can_overflow() const { return zone == ToolbarZone::Center; }
};

// Put the status beside Run. Keep both in view when the center group is full.
inline constexpr std::array top_toolbar{
    ToolbarItem{ShellAction::Sidebar, ToolbarZone::Leading, "View"},
    ToolbarItem{ShellAction::Navigate, ToolbarZone::Leading, "View"},
    ToolbarItem{ShellAction::Document, ToolbarZone::Leading, "File"},
    ToolbarItem{ShellAction::CanvasTools, ToolbarZone::Center, "View"},
    ToolbarItem{ShellAction::Inspector, ToolbarZone::Trailing, "View"},
    ToolbarItem{ShellAction::Search, ToolbarZone::Trailing, "Edit"},
    ToolbarItem{ShellAction::Run, ToolbarZone::Trailing, "Route"},
    ToolbarItem{ShellAction::Status, ToolbarZone::Trailing, "View"},
    ToolbarItem{ShellAction::Appearance, ToolbarZone::Trailing, "View"},
    ToolbarItem{ShellAction::More, ToolbarZone::Trailing, "View"},
};

struct ShellChrome {
    bool traffic_lights = false;
    bool edited_dot = false;
    // Give this path to the native file URL constructor. An empty path clears representedURL.
    std::filesystem::path represented_file;
    bool modified_title = false;
    std::optional<bool> dwm_dark_title;
    bool per_monitor_dpi_v2 = false;
    bool compositor_decorations = false;
    bool active_desktop_style = false;
};

// Read the same document and options as the canvas. Do not keep a second edit history.
ShellChrome shell_chrome(ShellHost host, const GuiDocument& document, const GuiThemeTokens& theme);
bool shell_options_valid(const GuiOptionState& options);

// The host maps the keys to native symbols. Qt uses the desktop bindings when available.
std::string_view pane_shortcut(ShellHost host, ShellPane pane);

struct ShellRect {
    int x = 0, y = 0, width = 0, height = 0;
    bool operator==(const ShellRect&) const = default;
};

// Use desktop pixels for window and monitor bounds. The first valid monitor is primary.
struct ShellBounds {
    ShellRect pixels;
    int scale_percent = 100;
    bool operator==(const ShellBounds&) const = default;
};

struct ShellSplit {
    int sidebar, canvas, inspector;
    static constexpr int divider = 1;
    int canvas_start() const { return sidebar == 0 ? 0 : sidebar + divider; }
    int inspector_start() const { return canvas_start() + canvas + (inspector == 0 ? 0 : divider); }
};

class NativeShell {
public:
    // Use logical points for the split view. The canvas gets all space below its minimum.
    static constexpr int min_side = 180, max_side = 480, min_canvas = 480;
    ShellSplit layout(int content_width) const;
    void resize(ShellPane pane, int points);
    // Call this from the toolbar, the View menu and its keyboard shortcut.
    void toggle(ShellPane pane, int content_width);

    ShellBounds bounds() const { return bounds_; }
    bool place(ShellBounds window, std::span<const ShellBounds> work_areas);
    // The host stores this record in the user's preferences. A failed load changes no state.
    std::string save() const;
    bool restore(std::string_view json, std::span<const ShellBounds> work_areas);

private:
    struct Side {
        int width;
        bool visible = true;
    };
    Side sidebar_{220}, inspector_{280};
    ShellPane priority_ = ShellPane::Sidebar;
    ShellBounds bounds_{{0, 0, 1024, 680}};
};

} // namespace kr
