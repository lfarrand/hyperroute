// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/a11y_tree_nav.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace kr {
namespace {

using Role = A11yRole;
using Action = A11yAction;
using Kind = A11yResult::Kind;

struct Roles {
    std::string_view aria, ax, uia, atspi;
};

Roles roles(Role role) {
    switch (role) {
        case Role::Toolbar: return {"toolbar", "AXToolbar", "ToolBar", "tool bar"};
        case Role::Sidebar: return {"navigation", "AXGroup", "Pane", "panel"};
        case Role::Inspector: return {"region", "AXGroup", "Pane", "panel"};
        case Role::List: return {"listbox", "AXList", "List", "list box"};
        case Role::Tree: return {"tree", "AXOutline", "Tree", "tree"};
        case Role::Pcb:
        case Role::Schematic:
        case Role::View3d: return {"application", "AXGroup", "Pane", "drawing area"};
        case Role::Button: return {"button", "AXButton", "Button", "push button"};
        case Role::Switch: return {"switch", "AXCheckBox", "CheckBox", "toggle button"};
        case Role::TextField: return {"textbox", "AXTextField", "Edit", "entry"};
        case Role::ListRow: return {"option", "AXRow", "ListItem", "list item"};
        case Role::TreeRow: return {"treeitem", "AXRow", "TreeItem", "tree item"};
        case Role::Status: return {"status", "AXStaticText", "Text", "status bar"};
        case Role::Footprint:
        case Role::Pad:
        case Role::Net:
        case Role::Track:
        case Role::DrcMarker:
        case Role::ErcMarker: return {"button", "AXButton", "Button", "push button"};
    }
    return {};
}

bool canvas(Role role) {
    return role == Role::Pcb || role == Role::Schematic || role == Role::View3d;
}

bool pane(Role role) {
    return role == Role::Toolbar || role == Role::Sidebar || role == Role::Inspector ||
           role == Role::List || role == Role::Tree || canvas(role);
}

bool object(Role role) {
    return role == Role::Footprint || role == Role::Pad || role == Role::Net ||
           role == Role::Track || role == Role::DrcMarker || role == Role::ErcMarker;
}

std::vector<Action> actions(const A11yNode& n) {
    if (!n.enabled || n.role == Role::Status) return {};
    if (canvas(n.role)) {
        std::vector<Action> result{Action::Focus, Action::Pan, Action::ZoomIn, Action::ZoomOut, Action::Fit};
        if (n.role == Role::View3d) result.push_back(Action::Orbit);
        return result;
    }
    if (pane(n.role)) return {};
    if (object(n.role)) {
        std::vector<Action> result{Action::Focus, Action::Select, Action::Inspect};
        if (n.editable) result.push_back(Action::Edit);
        return result;
    }
    if (n.role == Role::Switch) return {Action::Focus, Action::Toggle};
    if (n.role == Role::TextField) return {Action::Focus, Action::Edit};
    if (n.role == Role::ListRow || n.role == Role::TreeRow)
        return {Action::Focus, Action::Select, Action::Invoke};
    return {Action::Focus, Action::Invoke};
}

std::string description(const A11yNode& n) {
    std::string text = n.name;
    if (!n.value.empty()) text += ", " + n.value;
    if (n.role == Role::Switch) text += n.checked ? ", on" : ", off";
    if (n.selected) text += ", selected";
    if (!n.enabled) text += ", unavailable";
    return text;
}

} // namespace

bool A11yTreeNav::sync(std::vector<A11yNode> nodes) {
    std::unordered_map<std::string, Location> locations;
    std::vector<Pane> panes;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto& n = nodes[i];
        if (n.id.empty() || n.name.empty() || n.bounds.width <= 0 || n.bounds.height <= 0 ||
            roles(n.role).aria.empty() || locations.contains(n.id)) return false;
        if (pane(n.role)) {
            if (!n.parent.empty()) return false;
            panes.push_back({i, {}});
        } else {
            const auto parent = locations.find(n.parent);
            if (parent == locations.end() || parent->second.pane != panes.size() - 1) return false;
            const auto& group = nodes[parent->second.index];
            if (!pane(group.role) && group.role != Role::TreeRow) return false;
            if (canvas(group.role) != object(n.role)) return false;
            n.enabled = n.enabled && group.enabled;
        }
        auto& stops = panes.back().stops;
        locations.emplace(n.id, Location{i, panes.size() - 1, stops.size()});
        if (n.enabled && n.role != Role::Status && (!pane(n.role) || canvas(n.role)))
            stops.push_back(i);
    }

    // Only compare semantic changes. A pan or a DPI change can move thousands
    // of objects without changing the text of any live region.
    for (const auto& n : nodes) {
        if (!n.live && n.id != focus_) continue;
        const auto old = locations_.find(n.id);
        if (old == locations_.end() || description(nodes_[old->second.index]) != description(n))
            announcements_.push_back({n.id, description(n)});
    }
    nodes_ = std::move(nodes);
    panes_ = std::move(panes);
    locations_ = std::move(locations);
    const auto current = locations_.find(focus_);
    if (current == locations_.end() || actions(nodes_[current->second.index]).empty()) blur();
    return true;
}

std::vector<A11yElement> A11yTreeNav::project() const {
    std::vector<A11yElement> result;
    result.reserve(nodes_.size());
    const bool mac = host_ == ShellHost::AppKitSwiftUI;
    const bool win = host_ == ShellHost::WinUI3Win32;
    for (const auto& n : nodes_) {
        const auto r = roles(n.role);
        result.push_back({n, mac ? "NSAccessibility" : win ? "UIA" : "AT-SPI2",
                          mac ? r.ax : win ? r.uia : r.atspi, r.aria, actions(n), n.id == focus_});
    }
    return result;
}

std::vector<A11yAnnouncement> A11yTreeNav::take_announcements() {
    return std::exchange(announcements_, {});
}

A11yResult A11yTreeNav::move_to(std::size_t index) {
    const auto& node = nodes_[index];
    if (focus_ != node.id) {
        focus_ = node.id;
        announcements_.push_back({focus_, description(node)});
    }
    return {Kind::Focused, focus_};
}

A11yResult A11yTreeNav::perform(const std::string& id, Action action, int dx, int dy) {
    const auto it = locations_.find(id);
    if (it == locations_.end()) return {};
    const auto index = it->second.index;
    const auto& n = nodes_[index];
    const auto supported = actions(n);
    if (std::find(supported.begin(), supported.end(), action) == supported.end()) return {};
    if (action == Action::Focus) return move_to(index);
    const bool directional = action == Action::Pan || action == Action::Orbit;
    if (directional != (dx != 0 || dy != 0)) return {};
    return {Kind::Request, n.id, n.command, action, dx, dy};
}

A11yResult A11yTreeNav::cycle(bool backward, bool wrap) {
    const auto current = locations_.find(focus_);
    const auto count = panes_.size();
    // Walk a forward or reversed sequence, starting just past the current pane.
    const bool inside = current != locations_.end();
    const auto start = !inside ? 0 : backward ? count - current->second.pane : current->second.pane + 1;
    const auto end = wrap && inside ? start + count - 1 : count;
    for (auto i = start; i < end; ++i) {
        const auto index = backward ? count - 1 - i % count : i % count;
        const auto& stops = panes_[index].stops;
        if (!stops.empty()) return move_to(stops.front());
    }
    blur();
    return {backward ? Kind::LeaveBackward : Kind::LeaveForward};
}

A11yResult A11yTreeNav::key(const MenuKey& event) {
    if (event.command || event.option) return {};
    const auto& k = event.key;
    if (k == "F6" && event.control == (host_ == ShellHost::AppKitSwiftUI))
        return cycle(event.shift, true);
    if (event.control) return {};
    if (k == "Tab") return cycle(event.shift, false);
    if (focus_.empty()) return {};
    if (k == "Escape" || k == "Esc") {
        blur();
        return {Kind::Escape};
    }
    const auto at = locations_.at(focus_);
    const auto& group = panes_[at.pane];
    const auto& root = nodes_[group.root];
    const auto& n = nodes_[at.index];
    const int dx = (k == "ArrowRight") - (k == "ArrowLeft");
    const int dy = (k == "ArrowDown") - (k == "ArrowUp");
    const bool view = canvas(root.role);
    if (view && (dx || dy)) {
        const auto op = event.shift && root.role == Role::View3d ? Action::Orbit : Action::Pan;
        const int step = event.shift && op == Action::Pan ? 10 : 1;
        return perform(root.id, op, dx * step, dy * step);
    }
    if (view && (k == "+" || k == "=")) return perform(root.id, Action::ZoomIn);
    if (event.shift) return {};
    if (view && k == "-") return perform(root.id, Action::ZoomOut);
    if (view && (k == "F" || k == "0")) return perform(root.id, Action::Fit);

    const auto& stops = group.stops;
    if (k == "Home") return move_to(stops[view && stops.size() > 1 ? 1 : 0]);
    if (k == "End") return move_to(stops.back());
    if ((!view && (dx || dy)) || (view && (k == "PageDown" || k == "PageUp"))) {
        const bool previous = view ? k == "PageUp" : dx + dy < 0;
        const auto next = previous ? at.stop + stops.size() - 1 : at.stop + 1;
        return move_to(stops[next % stops.size()]);
    }
    if (k == "F2") return perform(n.id, Action::Edit);
    if (k != "Space" && k != "Enter" && k != "Return") return {};
    if (canvas(n.role) && stops.size() > 1) return move_to(stops[1]);
    if (object(n.role)) return perform(n.id, k == "Space" ? Action::Select : Action::Inspect);
    if (n.role == Role::TextField) return k == "Space" ? A11yResult{} : perform(n.id, Action::Edit);
    return perform(n.id, n.role == Role::Switch ? Action::Toggle : Action::Invoke);
}

std::optional<A11yRing> A11yTreeNav::ring(const ChromePolicy& chrome, GuiColor adjacent) const {
    if (focus_.empty() || adjacent.a != 1) return std::nullopt;
    const auto b = nodes_[locations_.at(focus_).index].bounds;
    constexpr int stroke = 2;
    constexpr auto low = std::numeric_limits<int>::min() + stroke;
    constexpr auto high = std::numeric_limits<int>::max() - 2 * stroke;
    if (b.x < low || b.y < low || b.width > high || b.height > high) return std::nullopt;
    for (const auto color : {chrome.focus, GuiColor{0, 0, 0}, GuiColor{1, 1, 1}}) {
        const double ratio = gui_contrast_ratio(color, adjacent);
        if (color.a == 1 && ratio >= 3)
            return A11yRing{{b.x - stroke, b.y - stroke, b.width + 2 * stroke, b.height + 2 * stroke},
                            stroke, color, ratio};
    }
    return std::nullopt;
}

bool meets_hit_target(ShellHost host, HitTarget kind, int logical_width, int logical_height) {
    const bool compact = kind == HitTarget::Compact;
    const int size = host == ShellHost::AppKitSwiftUI ? (compact ? 20 : 28) : (compact ? 24 : 32);
    return logical_width >= size && logical_height >= size;
}

} // namespace kr
