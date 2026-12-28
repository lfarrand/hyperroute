// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_menus.hpp"

#include "kr/gui_document.hpp"
#include "kr/gui_options.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>

namespace {
using namespace kr;
using enum ShellHost;

constexpr std::array hosts{AppKitSwiftUI, WinUI3Win32, Qt6};

MenuItem item(const NativeMenuBar& bar, std::string_view id) {
    for (const auto& menu : bar.menus)
        for (const auto& entry : menu.items)
            if (entry.id == id) return entry;
    FAIL("No menu item for " << id);
    return {};
}

TEST_CASE("Every toolbar action has one native menu item", "[native_menus]") {
    for (auto host : hosts) {
        const auto bar = native_menus(host, {}, 1200, GuiDocument{});
        const bool mac = host == AppKitSwiftUI;
        CHECK(bar.global() == mac);
        std::vector<std::string> expected{"File", "Edit", "View", "Route", "Place", "Inspect", "Window", "Help"};
        if (mac) expected.insert(expected.begin(), "HyperRoute");
        std::vector<std::string> titles;
        std::set<std::string> ids;
        std::set<ShellAction> actions;
        const std::set<std::string> dialogs{"open", "save-as", "settings", "import-cli", "load-preset",
                                            "save-preset", "export-gerber", "locate"};
        for (const auto& menu : bar.menus) {
            titles.push_back(menu.title);
            CHECK_FALSE(menu.items.empty());
            CHECK(menu.help_search == (mac && menu.title == "Help"));
            for (const auto& entry : menu.items) {
                CAPTURE(entry.id);
                CHECK(ids.insert(entry.id).second);
                CHECK(entry.dialog == dialogs.contains(entry.id));
                CHECK(entry.label.ends_with("...") == entry.dialog);
                if (entry.id == "settings") CHECK(menu.title == (mac ? "HyperRoute" : "Edit"));
                if (entry.id == "about") CHECK(menu.title == (mac ? "HyperRoute" : "Help"));
                if (!entry.toolbar) continue;
                CHECK(actions.insert(*entry.toolbar).second);
                auto it = std::ranges::find(top_toolbar, *entry.toolbar, &ToolbarItem::action);
                REQUIRE(it != top_toolbar.end());
                CHECK(menu.title == it->menu);
            }
        }
        CHECK(titles == expected);
        CHECK(actions.size() == top_toolbar.size());
        for (const auto& id : dialogs) CHECK(ids.contains(id));
        for (const auto& preset : gui_presets()) CHECK(ids.contains("preset." + preset.id));
        for (std::size_t i = 0; i < kGuiCategoryCount; ++i) CHECK(ids.contains("category." + std::to_string(i)));
        CHECK(bar.search("").size() == ids.size());
    }
}

TEST_CASE("The menu and key handler use the same platform shortcuts", "[native_menus]") {
    // Both GNOME and KDE use the Qt defaults until the desktop supplies a binding.
    for (auto host : hosts) {
        const auto bar = native_menus(host, {}, 1200, GuiDocument{});
        const bool mac = host == AppKitSwiftUI;
        const auto text = [&](std::string_view id, bool glyphs = false) {
            return shortcut_text(host, item(bar, id).keys.at(0), glyphs);
        };
        CHECK(text("palette") == (mac ? "Cmd+K" : "Ctrl+K"));
        CHECK(text("palette", true) == (mac ? "\xe2\x8c\x98K" : "Ctrl+K"));
        CHECK(text("settings") == (mac ? "Cmd+," : "Ctrl+,"));
        CHECK(text("open") == (mac ? "Cmd+O" : "Ctrl+O"));
        CHECK(text("save") == (mac ? "Cmd+S" : "Ctrl+S"));
        CHECK(text("save-as", true) == (mac ? "\xe2\x87\xa7\xe2\x8c\x98S" : "Ctrl+Shift+S"));
        CHECK(text("undo") == (mac ? "Cmd+Z" : "Ctrl+Z"));
        CHECK(text("redo") == (mac ? "Shift+Cmd+Z" : host == Qt6 ? "Ctrl+Shift+Z" : "Ctrl+Y"));
        CHECK(text("find") == (mac ? "Cmd+F" : "Ctrl+F"));
        CHECK(text("close") == (mac ? "Cmd+W" : "Ctrl+W"));
        CHECK(text("quit") == (mac ? "Cmd+Q" : host == Qt6 ? "Ctrl+Q" : "Alt+F4"));
        CHECK(text("zoom-in") == (mac ? "Cmd++" : "Ctrl++"));
        CHECK(text("zoom-out") == (mac ? "Cmd+-" : "Ctrl+-"));
        CHECK(text("fit") == (mac ? "Cmd+0" : "Ctrl+0"));
        CHECK(text("sidebar") == pane_shortcut(host, ShellPane::Sidebar));
        CHECK(text("inspector") == pane_shortcut(host, ShellPane::Inspector));
        CHECK(text("inspector", true) == (mac ? "\xe2\x8c\xa5\xe2\x8c\x98I" : "Ctrl+Shift+I"));
        CHECK(text("sidebar", true) == (mac ? "\xe2\x8c\x83\xe2\x8c\x98S" : "Ctrl+Shift+B"));
        CHECK(text("next-pane") == (mac ? "Ctrl+F6" : "F6"));
        CHECK(text("previous-pane") == (mac ? "Ctrl+Shift+F6" : "Shift+F6"));
        CHECK(item(bar, "palette").toolbar == ShellAction::Search);
        CHECK(bar.command(primary_key(host, "K")) == "palette");
        CHECK_FALSE(bar.command(primary_key(mac ? Qt6 : AppKitSwiftUI, "K")));

        std::set<std::string> used;
        const std::set<std::string> reserved{"Cmd+Space", "Cmd+Tab", "Cmd+H", "Alt+Tab", "Alt+F4"};
        for (const auto& menu : bar.menus) {
            for (const auto& entry : menu.items) {
                for (const auto& key : entry.keys) {
                    const auto chord = shortcut_text(host, key, false);
                    CAPTURE(entry.id, chord);
                    CHECK(used.insert(chord).second);
                    CHECK_FALSE(chord.starts_with("Win+"));
                    CHECK(reserved.contains(chord) == entry.system_key);
                    if (entry.system_key) CHECK(chord == "Alt+F4");
                    if (entry.enabled && !entry.system_key) CHECK(bar.command(key) == entry.id);
                    else CHECK_FALSE(bar.command(key));
                }
            }
        }
    }
}

TEST_CASE("View labels follow the space in the window and the workspace state", "[native_menus]") {
    NativeShell shell;
    NativeMenuState state;
    const auto build = [&](int width) { return native_menus(Qt6, shell, width, GuiDocument{}, state); };
    const auto initial = build(1200);
    CHECK(item(initial, "sidebar").label == "Hide Sidebar");
    CHECK(item(initial, "inspector").label == "Hide Inspector");
    CHECK(item(build(700), "inspector").label == "Show Inspector");
    CHECK_FALSE(item(build(500), "sidebar").enabled);
    shell.toggle(ShellPane::Inspector, 700);
    CHECK(item(build(700), "sidebar").label == "Show Sidebar");
    shell.toggle(ShellPane::Inspector, 1200);
    shell.toggle(ShellPane::Sidebar, 1200);
    state.live_connected = true;
    state.running = state.advanced = state.modified_only = state.board_view = state.drawer = true;
    state.can_run = state.status = false;
    state.layers = {{"F.Cu", true}, {"B.Cu", false}};
    auto changed = build(1200);
    CHECK(item(changed, "sidebar").label == "Show Sidebar");
    CHECK(item(changed, "inspector").label == "Show Inspector");
    CHECK(item(changed, "status").label == "Show Status");
    CHECK(item(changed, "drawer").label == "Hide Utility Drawer");
    CHECK(item(changed, "advanced").label == "Hide Advanced Options");
    CHECK(item(changed, "modified").label == "Show All Options");
    CHECK(item(changed, "workspace").label == "Show Options");
    CHECK(item(changed, "layer.0").label == "Hide F.Cu");
    CHECK(item(changed, "layer.1").label == "Show B.Cu");
    CHECK(item(changed, "run").label == "Stop HyperRoute");
    CHECK(item(changed, "run").enabled);
    CHECK(item(changed, "live").label == "Open Live UI");
    CHECK(item(changed, "live").enabled);
    CHECK(changed.command({"Esc"}) == "cancel");
    CHECK(changed.serialize() == build(1200).serialize());
    CHECK(changed.serialize() != initial.serialize());
    state.running = false;
    CHECK_FALSE(item(build(1200), "run").enabled);
}

TEST_CASE("The Help menu and palette rank labels before paths and keep disabled commands", "[native_menus]") {
    for (auto host : hosts) {
        const auto bar = native_menus(host, {}, 1200, GuiDocument{});
        const auto matches = bar.search("  SaVE\t");
        REQUIRE(matches.size() == 3);
        CHECK(matches[0].id == "save");
        CHECK_FALSE(matches[0].enabled);
        CHECK(matches[1].id == "save-as");
        CHECK(matches[2].id == "save-preset");
        CHECK(matches[2].enabled);
        CHECK(matches[1].path == "File > Save As...");
        CHECK(bar.search(matches[1].path).at(0).id == "save-as");
        CHECK(matches[1].category == "File");
        CHECK(matches[1].shortcut == (bar.global() ? "\xe2\x87\xa7\xe2\x8c\x98S" : "Ctrl+Shift+S"));
        CHECK(matches == bar.search("save"));
        CHECK_FALSE(bar.command(primary_key(host, "S")));
        CHECK(bar.search("save   AS").at(0).id == "save-as");
        CHECK(bar.search("file open").at(0).id == "open");
        CHECK(bar.search("palette").at(0).id == "palette");
        CHECK(bar.search("nspect").at(0).id == "inspector");
        CHECK(bar.search(bar.global() ? "Cmd+K" : "Ctrl+K").at(0).id == "palette");
        if (bar.global()) CHECK(bar.search("\xe2\x8c\x98K").at(0).id == "palette");
        CHECK(bar.search("missing command").empty());
        CHECK(bar.search(" \n") == bar.search(""));
        CHECK(bar.serialize() == native_menus(host, {}, 1200, GuiDocument{}).serialize());
    }
}

TEST_CASE("Preview, undo and redo follow the document history", "[native_menus]") {
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() /
        ("kr-menu-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".kicad_pcb");
    std::ofstream(path) << "(kicad_pcb (version 20260206) (generator \"pcbnew\"))\n";
    GuiDocument doc;
    doc.open(path);
    NativeMenuState state;
    state.undo_action = state.redo_action = "Change Revision...";
    const auto build = [&] { return native_menus(WinUI3Win32, {}, 1200, doc, state); };
    CHECK(item(build(), "undo").label == "Undo");
    CHECK(build().command({"S", true}) == "save");
    GuiCommand change;
    change.base_revision = doc.revision();
    change.edits.upsert_properties.push_back({"Revision", "B"});
    doc.stage(change);
    CHECK_FALSE(build().command({"S", true}));
    CHECK(item(build(), "accept").enabled);
    CHECK(build().command({"Esc"}) == "cancel");
    doc.accept();
    CHECK(item(build(), "undo").label == "Undo Change Revision");
    CHECK(item(build(), "reload").label == "Discard Edits and Reload");
    CHECK_FALSE(item(build(), "open").enabled);
    CHECK(build().command({"Z", true}) == "undo");
    doc.undo();
    CHECK(item(build(), "redo").label == "Redo Change Revision");
    CHECK(build().command({"Y", true}) == "redo");
    CHECK(build().command({"Z", true, false, true}) == "redo");
    CHECK(build().search("Ctrl+Shift+Z").at(0).enabled);
    doc.redo();
    REQUIRE(fs::remove(path));
    CHECK_FALSE(build().command({"Y", true}));
}

} // namespace
