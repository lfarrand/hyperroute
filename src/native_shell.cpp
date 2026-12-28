// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_shell.hpp"

#include "kr/gui_document.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_theme.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace kr {

ShellChrome shell_chrome(ShellHost host, const GuiDocument& document, const GuiThemeTokens& theme) {
    ShellChrome chrome;
    if (host == ShellHost::AppKitSwiftUI) {
        chrome.traffic_lights = true;
        chrome.represented_file = document.path();
        chrome.edited_dot = document.dirty();
    } else {
        chrome.modified_title = document.dirty();
        if (host == ShellHost::WinUI3Win32) {
            chrome.dwm_dark_title = theme.id == GuiThemeId::Dark;
            chrome.per_monitor_dpi_v2 = true;
        } else {
            chrome.compositor_decorations = true;
            chrome.active_desktop_style = true;
        }
    }
    return chrome;
}

bool shell_options_valid(const GuiOptionState& options) {
    return !gui_has_validation_errors(gui_validate_state(options));
}

std::string_view pane_shortcut(ShellHost host, ShellPane pane) {
    if (host == ShellHost::AppKitSwiftUI)
        return pane == ShellPane::Sidebar ? "Ctrl+Cmd+S" : "Option+Cmd+I";
    return pane == ShellPane::Sidebar ? "Ctrl+Shift+B" : "Ctrl+Shift+I";
}

ShellSplit NativeShell::layout(int content_width) const {
    const int width = std::max(0, content_width);
    int spare = width - min_canvas;
    const bool sidebar_first = priority_ == ShellPane::Sidebar;
    const auto& first = sidebar_first ? sidebar_ : inspector_;
    const auto& second = sidebar_first ? inspector_ : sidebar_;
    constexpr int slot = min_side + ShellSplit::divider;
    const auto take = [&](const Side& side, int reserve) {
        if (!side.visible || spare < slot) return 0;
        const int size = std::min(side.width, spare - ShellSplit::divider - reserve);
        spare -= size + ShellSplit::divider;
        return size;
    };
    // Give each pane its minimum before the active pane grows.
    const int a = take(first, second.visible && spare >= 2 * slot ? slot : 0);
    const int b = take(second, 0);
    return {sidebar_first ? a : b, spare + min_canvas, sidebar_first ? b : a};
}

void NativeShell::resize(ShellPane pane, int points) {
    auto& side = pane == ShellPane::Sidebar ? sidebar_ : inspector_;
    side.width = std::clamp(points, min_side, max_side);
    priority_ = pane;
}

void NativeShell::toggle(ShellPane pane, int content_width) {
    const auto split = layout(content_width);
    auto& side = pane == ShellPane::Sidebar ? sidebar_ : inspector_;
    // If neither pane fits, change the preference for the next larger window.
    const bool fits = content_width >= min_canvas + min_side + ShellSplit::divider;
    const bool shown = (pane == ShellPane::Sidebar ? split.sidebar : split.inspector) != 0;
    side.visible = fits ? !shown : !side.visible;
    if (side.visible) priority_ = pane;
}

namespace {
using Wide = std::int64_t;

bool valid(ShellBounds bounds) {
    const auto& r = bounds.pixels;
    return bounds.scale_percent >= 100 && bounds.scale_percent <= 300 &&
           r.width > 0 && r.height > 0 &&
           Wide{r.x} + r.width <= std::numeric_limits<int>::max() &&
           Wide{r.y} + r.height <= std::numeric_limits<int>::max();
}

Wide overlap(int a, int length_a, int b, int length_b) {
    return std::max<Wide>(0, std::min(Wide{a} + length_a, Wide{b} + length_b) - std::max(a, b));
}

bool integer(const detail::JsonValue& root, const char* key, int& value) {
    const auto it = root.obj_val.find(key);
    if (it == root.obj_val.end() || !it->second.is_int ||
        it->second.int_val < std::numeric_limits<int>::min() ||
        it->second.int_val > std::numeric_limits<int>::max()) return false;
    value = static_cast<int>(it->second.int_val);
    return true;
}

bool boolean(const detail::JsonValue& root, const char* key, bool& value) {
    const auto it = root.obj_val.find(key);
    if (it == root.obj_val.end() || it->second.kind != detail::JsonValue::Kind::Bool) return false;
    value = it->second.bool_val;
    return true;
}
} // namespace

bool NativeShell::place(ShellBounds window, std::span<const ShellBounds> work_areas) {
    if (!valid(window)) return false;
    auto& r = window.pixels;
    const ShellBounds* target = nullptr;
    Wide best = -1;
    for (const auto& area : work_areas) {
        if (!valid(area)) continue;
        const auto& m = area.pixels;
        const Wide score = overlap(r.x, r.width, m.x, m.width) * overlap(r.y, r.height, m.y, m.height);
        if (score > best) {
            best = score;
            target = &area;
        }
    }
    if (!target) return false;
    const auto& m = target->pixels;
    const auto fit = [&](int pixels, int minimum, int limit) {
        const Wide scaled = (Wide{pixels} * target->scale_percent + window.scale_percent / 2) /
                            window.scale_percent;
        const Wide floor = (Wide{minimum} * target->scale_percent + 99) / 100;
        return static_cast<int>(std::min<Wide>(limit, std::max(scaled, floor)));
    };
    r.width = fit(r.width, min_canvas, m.width);
    r.height = fit(r.height, 320, m.height);
    r.x = std::clamp(r.x, m.x, m.x + (m.width - r.width));
    r.y = std::clamp(r.y, m.y, m.y + (m.height - r.height));
    bounds_ = {r, target->scale_percent};
    return true;
}

std::string NativeShell::save() const {
    const auto& r = bounds_.pixels;
    const auto flag = [](bool b) { return b ? "true" : "false"; };
    return "{\"version\":1,\"x\":" + std::to_string(r.x) + ",\"y\":" + std::to_string(r.y) +
           ",\"width\":" + std::to_string(r.width) + ",\"height\":" + std::to_string(r.height) +
           ",\"scale\":" + std::to_string(bounds_.scale_percent) +
           ",\"sidebar\":" + std::to_string(sidebar_.width) +
           ",\"inspector\":" + std::to_string(inspector_.width) +
           ",\"show_sidebar\":" + flag(sidebar_.visible) +
           ",\"show_inspector\":" + flag(inspector_.visible) +
           ",\"sidebar_first\":" + flag(priority_ == ShellPane::Sidebar) + "}";
}

bool NativeShell::restore(std::string_view json, std::span<const ShellBounds> work_areas) {
    detail::JsonValue root;
    std::string error;
    if (json.size() > 4096 || !detail::StrictJsonParser(json).parse(root, error)) return false;
    NativeShell next;
    ShellBounds window;
    auto& r = window.pixels;
    int version;
    bool first;
    if (root.obj_val.size() != 11 || !integer(root, "version", version) || version != 1 ||
        !integer(root, "x", r.x) || !integer(root, "y", r.y) ||
        !integer(root, "width", r.width) || !integer(root, "height", r.height) ||
        !integer(root, "scale", window.scale_percent) ||
        !integer(root, "sidebar", next.sidebar_.width) || !integer(root, "inspector", next.inspector_.width) ||
        !boolean(root, "show_sidebar", next.sidebar_.visible) ||
        !boolean(root, "show_inspector", next.inspector_.visible) || !boolean(root, "sidebar_first", first) ||
        !next.place(window, work_areas)) return false;
    next.resize(ShellPane::Sidebar, next.sidebar_.width);
    next.resize(ShellPane::Inspector, next.inspector_.width);
    next.priority_ = first ? ShellPane::Sidebar : ShellPane::Inspector;
    *this = next;
    return true;
}

} // namespace kr
