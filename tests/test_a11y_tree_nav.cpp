// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/a11y_tree_nav.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <set>

namespace {
using namespace kr;
using Role = A11yRole;
using Action = A11yAction;
using Kind = A11yResult::Kind;
using Nodes = std::vector<A11yNode>;

constexpr std::array hosts{ShellHost::AppKitSwiftUI, ShellHost::WinUI3Win32, ShellHost::Qt6};
constexpr std::array views{Role::Pcb, Role::Schematic, Role::View3d};
constexpr ShellRect bounds{-90, 42, 36, 32};

MenuKey shifted(std::string key) {
    return {key, false, false, true};
}

Nodes shell() {
    return {
        {"bar", "", "Document", Role::Toolbar, bounds},
        {"open", "bar", "Open", Role::Button, bounds, "", "open"},
        {"save", "bar", "Save", Role::Button, bounds, "", "save", false},
        {"side", "", "Sidebar", Role::Sidebar, bounds},
        {"find", "side", "Search", Role::TextField, bounds, "", "find"},
        {"layers", "side", "Layers", Role::ListRow, bounds, "", "layers"},
        {"parts", "", "Components", Role::Tree, bounds},
        {"board", "parts", "Board", Role::TreeRow, bounds},
        {"item", "board", "U1", Role::TreeRow, bounds},
        {"opts", "", "Options", Role::Inspector, bounds},
        {"snap", "opts", "Snap", Role::Switch, bounds},
        {"routes", "", "Routes", Role::List, bounds},
        {"route", "routes", "Route preview", Role::ListRow, bounds, "", "run"},
        {"status", "routes", "Progress", Role::Status, bounds, "Idle", "", true, false, false, false, true}
    };
}

void append_view(Nodes& nodes, Role view, const std::string& id) {
    nodes.push_back({id, "", "Design", view, bounds});
    nodes.push_back({id + "/u1", id, "U1", Role::Footprint, bounds, "MCU", "", true, false, false, true});
    nodes.push_back({id + "/pad", id, "Pad 1", Role::Pad, bounds});
    nodes.push_back({id + "/net", id, "GND", Role::Net, bounds});
    nodes.push_back({id + "/track", id, "Trace", Role::Track, bounds});
    nodes.push_back({id + "/drc", id, "Clearance", Role::DrcMarker, bounds});
    nodes.push_back({id + "/erc", id, "Unconnected", Role::ErcMarker, bounds});
}

A11yNode& node(Nodes& nodes, const std::string& id) {
    auto it = std::find_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.id == id; });
    REQUIRE(it != nodes.end());
    return *it;
}

TEST_CASE("Keyboard requests from launch to save use the current document snapshot", "[a11y_tree_nav]") {
    for (auto host : hosts) {
        A11yTreeNav nav(host);
        Nodes nodes = shell();
        REQUIRE(nav.sync(nodes));
        CHECK(nav.key({"Tab"}).target == "open");
        const auto open = nav.key({"Enter"});
        REQUIRE(open.kind == Kind::Request);
        CHECK(open.command == "open");
        CHECK(open.action == Action::Invoke);

        append_view(nodes, Role::Pcb, "pcb");
        node(nodes, "save").enabled = true;
        REQUIRE(nav.sync(nodes));
        CHECK(nav.key({"Tab"}).target == "find");
        const auto search = nav.key({"Enter"});
        REQUIRE(search.action == Action::Edit);
        CHECK(search.command == "find");
        node(nodes, search.target).value = "U1";
        REQUIRE(nav.sync(nodes));
        CHECK(nav.key({"Tab"}).target == "board");
        CHECK(nav.key({"ArrowDown"}).target == "item");
        CHECK(nav.key({"Space"}).target == "item");
        CHECK(nav.key({"Tab"}).target == "snap");
        CHECK(nav.key({"Tab"}).target == "route");
        CHECK(nav.key({"Tab"}).target == "pcb");
        CHECK(nav.key({"PageDown"}).target == "pcb/u1");
        const auto select = nav.key({"Space"});
        REQUIRE(select.action == Action::Select);
        node(nodes, select.target).selected = true;
        REQUIRE(nav.sync(nodes));
        const auto inspect = nav.key({"Enter"});
        CHECK(inspect.action == Action::Inspect);
        CHECK(inspect.target == "pcb/u1");
        const auto edit = nav.key({"F2"});
        REQUIRE(edit.action == Action::Edit);
        CHECK(edit.target == inspect.target);
        node(nodes, edit.target).value = "MCU, rotated 90 degrees";
        REQUIRE(nav.sync(nodes));
        CHECK(nav.focus() == edit.target);
        CHECK(nav.key(shifted("Tab")).target == "route");
        const auto run = nav.key({"Enter"});
        REQUIRE(run.command == "run");
        node(nodes, "status").value = "Preview ready";
        REQUIRE(nav.sync(nodes));
        const auto notices = nav.take_announcements();
        REQUIRE_FALSE(notices.empty());
        CHECK(notices.back().message == "Progress, Preview ready");
        CHECK(nav.key({"Tab"}).target == "pcb");
        CHECK(nav.key({"F6", host == ShellHost::AppKitSwiftUI}).target == "open");
        CHECK(nav.key({"ArrowRight"}).target == "save");
        CHECK(nav.key({"Enter"}).command == "save");
    }
}

TEST_CASE("Every focusable control and object has a way out of its pane", "[a11y_tree_nav]") {
    auto nodes = shell();
    append_view(nodes, Role::Pcb, "pcb");
    append_view(nodes, Role::Schematic, "sch");
    append_view(nodes, Role::View3d, "3d");
    for (auto host : hosts) {
        A11yTreeNav nav(host);
        REQUIRE(nav.sync(nodes));
        const bool mac = host == ShellHost::AppKitSwiftUI;
        const MenuKey f6{"F6", mac}, back{"F6", mac, false, true};
        for (const auto& el : nav.project()) {
            if (el.actions.empty()) continue;
            const auto& id = el.node.id;
            CAPTURE(id);
            const auto pane_id = [&](std::string current) {
                while (!node(nodes, current).parent.empty()) current = node(nodes, current).parent;
                return current;
            };
            for (const auto& key : {MenuKey{"Tab"}, shifted("Tab"), f6, back, MenuKey{"Esc"}}) {
                REQUIRE(nav.perform(id, Action::Focus).kind == Kind::Focused);
                const auto result = nav.key(key);
                if (result.kind == Kind::Focused) {
                    CHECK(key.key != "Esc");
                    CHECK(pane_id(result.target) != pane_id(id));
                } else {
                    CHECK(nav.focus().empty());
                    CHECK(key.key != "F6");
                    CHECK(result.kind == (key.key == "Esc" ? Kind::Escape :
                                          key.shift ? Kind::LeaveBackward : Kind::LeaveForward));
                }
            }
        }
        CHECK(nav.key(shifted("Tab")).target == "3d");
        CHECK(nav.key(f6).target == "open");
        CHECK(nav.key(back).target == "3d");
        CHECK(nav.key({"F6", !mac}).kind == Kind::Unhandled);
        CHECK(nav.key({"Tab", false, true}).kind == Kind::Unhandled);
        CHECK(nav.key({"Tab", false, false, false, true}).kind == Kind::Unhandled);
        CHECK(nav.key({"Tab"}).kind == Kind::LeaveForward);
        CHECK(nav.key({"Enter"}).kind == Kind::Unhandled);
    }
}

TEST_CASE("Single, empty and disabled groups cannot trap the keyboard", "[a11y_tree_nav]") {
    A11yTreeNav nav(ShellHost::Qt6);
    CHECK(nav.key({"Tab"}).kind == Kind::LeaveForward);
    CHECK(nav.key(shifted("Tab")).kind == Kind::LeaveBackward);
    auto nodes = shell();
    for (auto& n : nodes) if (n.parent.empty()) n.enabled = false;
    REQUIRE(nav.sync(nodes));
    CHECK(nav.perform("item", Action::Invoke).kind == Kind::Unhandled);
    CHECK(nav.key({"F6"}).kind == Kind::LeaveForward);
    node(nodes, "side").enabled = true;
    REQUIRE(nav.sync(nodes));
    CHECK(nav.key({"Tab"}).target == "find");
    CHECK(nav.key({"F6"}).kind == Kind::LeaveForward);
    CHECK(nav.key(shifted("Tab")).target == "find");
    CHECK(nav.key(shifted("Tab")).kind == Kind::LeaveBackward);
    CHECK(nav.key({"Tab"}).target == "find");
    node(nodes, "find").enabled = false;
    REQUIRE(nav.sync(nodes));
    CHECK(nav.focus().empty());
    CHECK(nav.key({"Tab"}).target == "layers");
    REQUIRE(nav.sync({}));
    CHECK(nav.focus().empty());
}

TEST_CASE("Rows, switches and toolbar controls share keyboard and accessible actions", "[a11y_tree_nav]") {
    A11yTreeNav nav(ShellHost::Qt6);
    auto nodes = shell();
    REQUIRE(nav.sync(nodes));
    CHECK(nav.key({"Tab"}).target == "open");
    CHECK(nav.key({"ArrowLeft"}).target == "open");
    CHECK(nav.key({"Tab"}).target == "find");
    CHECK(nav.key({"Space"}).kind == Kind::Unhandled);
    CHECK(nav.key({"ArrowUp"}).target == "layers");
    CHECK(nav.key({"Home"}).target == "find");
    CHECK(nav.key({"End"}).target == "layers");
    for (const auto& id : {"layers", "item", "route", "snap", "open"}) {
        REQUIRE(nav.perform(id, Action::Focus).kind == Kind::Focused);
        const auto op = node(nodes, id).role == Role::Switch ? Action::Toggle : Action::Invoke;
        for (const auto& key : {"Space", "Enter", "Return"}) {
            const auto result = nav.key({key});
            CHECK(result.kind == Kind::Request);
            CHECK(result.target == id);
            CHECK(result.action == op);
            CHECK(result.command == nav.perform(id, op).command);
        }
    }
    CHECK(nav.perform("save", Action::Invoke).kind == Kind::Unhandled);
    CHECK(nav.perform("missing", Action::Focus).kind == Kind::Unhandled);
    CHECK(nav.perform("open", Action::Invoke, 1).kind == Kind::Unhandled);
    CHECK(nav.key({"+"}).kind == Kind::Unhandled);
    CHECK(nav.key(shifted("Enter")).kind == Kind::Unhandled);
    CHECK(nav.key({"F2"}).kind == Kind::Unhandled);
}

TEST_CASE("Canvas camera commands address the view while focus stays on the part", "[a11y_tree_nav]") {
    for (auto role : views) {
        Nodes nodes;
        append_view(nodes, role, "view");
        A11yTreeNav nav(ShellHost::WinUI3Win32);
        REQUIRE(nav.sync(nodes));
        CHECK(nav.key({"Tab"}).target == "view");
        CHECK(nav.key({"Enter"}).target == "view/u1");
        CHECK(nav.key({"PageUp"}).target == "view");
        CHECK(nav.key({"PageUp"}).target == "view/erc");
        CHECK(nav.key({"F2"}).kind == Kind::Unhandled);
        CHECK(nav.key({"Home"}).target == "view/u1");
        for (const auto& k : {"ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"}) {
            const auto pan = nav.key({k});
            CHECK(pan.action == Action::Pan);
            CHECK(pan.target == "view");
            CHECK(pan.dx == (std::string_view(k) == "ArrowLeft" ? -1 : std::string_view(k) == "ArrowRight"));
            CHECK(pan.dy == (std::string_view(k) == "ArrowUp" ? -1 : std::string_view(k) == "ArrowDown"));
            const auto fast = nav.key(shifted(k));
            CHECK(fast.action == (role == Role::View3d ? Action::Orbit : Action::Pan));
            CHECK(fast.dx == pan.dx * (role == Role::View3d ? 1 : 10));
            CHECK(fast.dy == pan.dy * (role == Role::View3d ? 1 : 10));
        }
        CHECK(nav.perform("view", Action::Pan).kind == Kind::Unhandled);
        CHECK(nav.key(shifted("+")).action == Action::ZoomIn);
        CHECK(nav.key({"="}).action == Action::ZoomIn);
        CHECK(nav.key({"-"}).action == Action::ZoomOut);
        CHECK(nav.key({"0"}).action == Action::Fit);
        CHECK(nav.key({"F"}).action == Action::Fit);
        CHECK(nav.focus() == "view/u1");
        CHECK(nav.key({"Escape"}).kind == Kind::Escape);
    }
}

TEST_CASE("Platform snapshots preserve stable identity, semantics and screen bounds", "[a11y_tree_nav]") {
    for (auto host : hosts) {
        A11yTreeNav nav(host);
        auto nodes = shell();
        append_view(nodes, Role::Pcb, "pcb");
        append_view(nodes, Role::Schematic, "sch");
        append_view(nodes, Role::View3d, "3d");
        REQUIRE(nav.sync(nodes));
        REQUIRE(nav.perform("sch/u1", Action::Focus).kind == Kind::Focused);
        REQUIRE(nav.take_announcements().size() == 2);
        auto& part = node(nodes, "sch/u1");
        part.bounds = {120, -12, 21, 24};
        std::swap(node(nodes, "sch/pad"), part);
        REQUIRE(nav.sync(nodes));
        CHECK(nav.take_announcements().empty());
        node(nodes, "sch/u1").selected = true;
        node(nodes, "sch/u1").value = "Edited";
        REQUIRE(nav.sync(nodes));
        const auto events = nav.take_announcements();
        REQUIRE(events.size() == 1);
        CHECK(events.front().id == "sch/u1");
        CHECK(events.front().message == "U1, Edited, selected");
        const bool mac = host == ShellHost::AppKitSwiftUI;
        const bool win = host == ShellHost::WinUI3Win32;
        std::set<std::string> ids;
        const auto tree = nav.project();
        REQUIRE(tree.size() == nodes.size());
        for (const auto& el : tree) {
            const auto& n = el.node;
            CHECK(ids.insert(n.id).second);
            CHECK(el.api == (mac ? "NSAccessibility" : win ? "UIA" : "AT-SPI2"));
            CHECK_FALSE(el.aria_role.empty());
            CHECK_FALSE(el.native_role.empty());
            CHECK(n.name == node(nodes, n.id).name);
            CHECK(n.parent == node(nodes, n.id).parent);
            CHECK(el.focused == (n.id == "sch/u1"));
            if (n.id == "snap") {
                CHECK(el.aria_role == "switch");
                CHECK(el.native_role == (mac ? "AXCheckBox" : win ? "CheckBox" : "toggle button"));
            }
            if (n.id == "sch/u1") {
                CHECK(n.bounds == ShellRect{120, -12, 21, 24});
                CHECK(n.selected);
                CHECK(n.value == "Edited");
                CHECK(el.native_role == (mac ? "AXButton" : win ? "Button" : "push button"));
                CHECK(el.actions == std::vector{Action::Focus, Action::Select, Action::Inspect, Action::Edit});
            }
            for (const auto op : el.actions) {
                const bool direction = op == Action::Pan || op == Action::Orbit;
                CHECK(nav.perform(n.id, op, direction ? -1 : 0).kind ==
                      (op == Action::Focus ? Kind::Focused : Kind::Request));
            }
        }
    }
}

TEST_CASE("Reject malformed updates atomically and announce switch changes once", "[a11y_tree_nav]") {
    A11yTreeNav nav(ShellHost::Qt6);
    auto nodes = shell();
    REQUIRE(nav.sync(nodes));
    REQUIRE(nav.perform("snap", Action::Focus).kind == Kind::Focused);
    auto announcements = nav.take_announcements();
    REQUIRE(announcements.size() == 2);
    CHECK(announcements.back().message == "Snap, off");
    node(nodes, "snap").checked = true;
    for (auto bad : Nodes{{"snap", "routes", "Duplicate", Role::Button, bounds},
                          {"orphan", "missing", "Orphan", Role::ListRow, bounds},
                          {"child", "route", "Nested", Role::ListRow, bounds},
                          {"wrong", "routes", "Pad", Role::Pad, bounds},
                          {"bad", "routes", "View", Role::Pcb, bounds},
                          {"flat", "routes", "Flat", Role::Button, {}},
                          {"", "routes", "Blank", Role::Button, bounds},
                          {"id", "routes", "", Role::Button, bounds}}) {
        nodes.push_back(bad);
        CHECK_FALSE(nav.sync(nodes));
        nodes.pop_back();
        CHECK(nav.focus() == "snap");
        CHECK(nav.take_announcements().empty());
    }
    REQUIRE(nav.sync(nodes));
    REQUIRE(nav.sync(nodes));
    announcements = nav.take_announcements();
    REQUIRE(announcements.size() == 1);
    CHECK(announcements.front().message == "Snap, on");
}

TEST_CASE("Focus rings surround screen bounds with opaque 3 to 1 contrast", "[a11y_tree_nav]") {
    A11yTreeNav nav(ShellHost::Qt6);
    auto nodes = shell();
    REQUIRE(nav.sync(nodes));
    auto chrome = chrome_policy({}, 0);
    const GuiColor white{1, 1, 1}, black{0, 0, 0};
    CHECK_FALSE(nav.ring(chrome, white));
    REQUIRE(nav.key({"Tab"}).kind == Kind::Focused);
    for (auto adjacent : {white, black, chrome.background}) {
        for (auto preferred : {chrome.focus, adjacent, GuiColor{1, 1, 1, 0.1f}}) {
            chrome.focus = preferred;
            auto ring = nav.ring(chrome, adjacent);
            REQUIRE(ring);
            CHECK(ring->outer == ShellRect{-92, 40, 40, 36});
            CHECK(ring->thickness == 2);
            CHECK(ring->color.a == 1);
            CHECK(ring->contrast == gui_contrast_ratio(ring->color, adjacent));
            CHECK(ring->contrast >= 3);
        }
    }
    CHECK_FALSE(nav.ring(chrome, {0, 0, 0, 0}));
    node(nodes, "open").bounds.x = std::numeric_limits<int>::min();
    REQUIRE(nav.sync(nodes));
    CHECK_FALSE(nav.ring(chrome, white));
}

TEST_CASE("Hit targets meet both dimensions in host logical units", "[a11y_tree_nav]") {
    for (auto host : hosts) {
        const bool mac = host == ShellHost::AppKitSwiftUI;
        for (auto kind : {HitTarget::Compact, HitTarget::Primary}) {
            const int size = kind == HitTarget::Compact ? (mac ? 20 : 24) : (mac ? 28 : 32);
            CHECK(meets_hit_target(host, kind, size, size));
            CHECK_FALSE(meets_hit_target(host, kind, size - 1, size + 1));
            CHECK_FALSE(meets_hit_target(host, kind, size + 1, size - 1));
        }
    }
}
} // namespace
