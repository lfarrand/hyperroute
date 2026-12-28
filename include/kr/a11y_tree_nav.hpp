// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/native_menus.hpp"
#include "kr/os_accessibility.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kr {

enum class A11yRole {
    Toolbar, Sidebar, Inspector, List, Tree, Pcb, Schematic, View3d,
    Button, Switch, TextField, ListRow, TreeRow, Status,
    Footprint, Pad, Net, Track, DrcMarker, ErcMarker
};

enum class A11yAction {
    Focus, Invoke, Toggle, Select, Inspect, Edit, Pan, Orbit, ZoomIn, ZoomOut, Fit
};

// Supply visible panes in tab order and their members in reading order. Pane
// roots have no parent. Use persistent, view-qualified IDs, never row indices.
// Bounds are screen coordinates in the destination host's coordinate system.
struct A11yNode {
    std::string id, parent, name;
    A11yRole role;
    ShellRect bounds;
    std::string value{}, command{}; // NativeMenu item ID for shell commands.
    // editable grants the optional canvas Edit action. A text field uses
    // the host editor for text input, caret movement and search submission.
    bool enabled = true, selected = false, checked = false, editable = false;
    bool live = false;
};

struct A11yElement {
    A11yNode node;
    std::string_view api, native_role, aria_role;
    std::vector<A11yAction> actions;
    bool focused;
};

struct A11yAnnouncement {
    std::string id, message;
};

// Only Request needs a host operation. Apply it to the document or view, then
// sync the resulting state. Never announce a successful edit before it occurs.
struct A11yResult {
    enum class Kind { Unhandled, Focused, LeaveForward, LeaveBackward, Escape, Request };
    Kind kind = Kind::Unhandled;
    std::string target{}, command{};
    A11yAction action = A11yAction::Focus;
    int dx = 0, dy = 0;
};

struct A11yRing {
    ShellRect outer;
    int thickness;
    GuiColor color;
    double contrast;
};

enum class HitTarget { Compact, Primary };
bool meets_hit_target(ShellHost host, HitTarget kind, int logical_width, int logical_height);

// UI thread. Each composite has one Tab stop. Arrows traverse its controls.
// On a canvas use PageUp/PageDown or Home/End to browse objects, Space to
// select, Enter to inspect and F2 to edit. Return Leave* to the host focus chain.
class A11yTreeNav {
public:
    explicit A11yTreeNav(ShellHost host) : host_(host) {}
    // Reject malformed snapshots without disturbing the last valid tree.
    bool sync(std::vector<A11yNode> nodes);
    std::vector<A11yElement> project() const;
    std::vector<A11yAnnouncement> take_announcements();
    std::string_view focus() const { return focus_; }
    void blur() { focus_.clear(); }
    // Pan and Orbit require a nonzero direction. All other actions take (0, 0).
    A11yResult perform(const std::string& id, A11yAction action, int dx = 0, int dy = 0);
    A11yResult key(const MenuKey& key);
    // Pass the opaque color immediately outside the control. Use the current
    // chrome policy's focus color if it has sufficient contrast there.
    std::optional<A11yRing> ring(const ChromePolicy& chrome, GuiColor adjacent) const;

private:
    struct Pane {
        std::size_t root;
        std::vector<std::size_t> stops;
    };
    struct Location {
        std::size_t index, pane, stop;
    };
    A11yResult move_to(std::size_t index);
    A11yResult cycle(bool backward, bool wrap);
    ShellHost host_;
    std::vector<A11yNode> nodes_;
    std::vector<Pane> panes_;
    std::unordered_map<std::string, Location> locations_;
    std::string focus_;
    std::vector<A11yAnnouncement> announcements_;
};

} // namespace kr
