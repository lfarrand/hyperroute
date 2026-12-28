// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_shell.hpp"

#include "kr/gui_document.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_theme.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>

namespace {
using namespace kr;
using enum ShellPane;

constexpr ShellBounds primary{{0, 0, 1920, 1080}};
constexpr ShellBounds left{{-2560, -200, 2560, 1440}, 150};
constexpr std::array monitors{primary, left};

TEST_CASE("The split view keeps the canvas and both dividers in the window", "[native_shell]") {
    NativeShell shell;
    shell.resize(Sidebar, -10);
    shell.resize(Inspector, 999);
    CHECK(shell.layout(3840).sidebar == 180);
    CHECK(shell.layout(3840).inspector == 480);
    shell.resize(Sidebar, 480);
    for (const auto pane : {Sidebar, Inspector}) {
        shell.resize(pane, 480);
        for (int width : {-10, 0, 479, 480, 660, 661, 841, 842, 1024, 1442, 3840}) {
            CAPTURE(width);
            const auto split = shell.layout(width);
            CHECK(split.canvas >= std::clamp(width, 0, 480));
            CHECK(split.inspector_start() + split.inspector == std::max(0, width));
            CHECK(split.canvas_start() == split.sidebar + (split.sidebar ? 1 : 0));
            CHECK(split.inspector_start() == split.canvas_start() + split.canvas + (split.inspector ? 1 : 0));
            for (int side : {split.sidebar, split.inspector}) {
                CHECK((side == 0 || (side >= 180 && side <= 480)));
            }
            CHECK((split.sidebar != 0) + (split.inspector != 0) == (width >= 661) + (width >= 842));
        }
        const auto narrow = shell.layout(1024);
        CHECK((pane == Sidebar ? narrow.sidebar : narrow.inspector) == 362);
        CHECK(narrow.canvas == 480);
    }
}

TEST_CASE("A pane can close and open again without loss of its width", "[native_shell]") {
    NativeShell shell;
    shell.resize(Sidebar, 251);
    shell.resize(Inspector, 289);
    shell.toggle(Inspector, 1024);
    CHECK(shell.layout(1024).inspector == 0);
    CHECK(shell.layout(1024).canvas == 772);
    shell.toggle(Sidebar, 1024);
    CHECK(shell.layout(1024).canvas == 1024);
    shell.toggle(Inspector, 1024);
    CHECK(shell.layout(1024).inspector == 289);
    CHECK(shell.layout(1024).sidebar == 0);
    shell.toggle(Sidebar, 1024);
    CHECK(shell.layout(1024).sidebar == 251);
    CHECK(shell.layout(700).inspector == 0);
    shell.toggle(Inspector, 700);
    CHECK(shell.layout(700).inspector == 219);
    CHECK(shell.layout(700).sidebar == 0);
    CHECK(shell.layout(480).canvas == 480);
    CHECK(shell.layout(3840).sidebar == 251);
    CHECK(shell.layout(3840).inspector == 289);
}

TEST_CASE("The View commands and toolbar toggles use the same pane state", "[native_shell]") {
    NativeShell shell;
    for (const auto& item : top_toolbar) {
        const auto pane = item.pane();
        if (!pane) {
            CHECK(item.action != ShellAction::Sidebar);
            CHECK(item.action != ShellAction::Inspector);
            continue;
        }
        REQUIRE(*pane == (item.action == ShellAction::Sidebar ? Sidebar : Inspector));
        shell.toggle(*pane, 1024);
        const auto closed = shell.layout(1024);
        CHECK((*pane == Sidebar ? closed.sidebar : closed.inspector) == 0);
        shell.toggle(*pane, 480);
        CHECK(shell.layout(480).canvas == 480);
        shell.toggle(*pane, 480);
        const auto larger = shell.layout(1024);
        CHECK((*pane == Sidebar ? larger.sidebar : larger.inspector) == 0);
        shell.toggle(*pane, 1024);
        CHECK(shell.layout(1024).canvas == 522);
    }
}

TEST_CASE("The top toolbar keeps primary controls in view", "[native_shell]") {
    int fixed = 0;
    for (const auto& item : top_toolbar) {
        CHECK_FALSE(item.menu.empty());
        if (item.action == ShellAction::Sidebar || item.action == ShellAction::Inspector) {
            CHECK(item.menu == "View");
            CHECK_FALSE(item.can_overflow());
            CHECK(item.zone == (item.action == ShellAction::Sidebar ? ToolbarZone::Leading : ToolbarZone::Trailing));
            ++fixed;
        }
        if (item.action == ShellAction::Run || item.action == ShellAction::Status ||
            item.action == ShellAction::Appearance) {
            CHECK(item.zone == ToolbarZone::Trailing);
            CHECK_FALSE(item.can_overflow());
            ++fixed;
        }
        if (item.action == ShellAction::CanvasTools) CHECK(item.can_overflow());
    }
    CHECK(fixed == 5);
    CHECK(pane_shortcut(ShellHost::AppKitSwiftUI, Sidebar) == "Ctrl+Cmd+S");
    CHECK(pane_shortcut(ShellHost::AppKitSwiftUI, Inspector) == "Option+Cmd+I");
    for (const auto host : {ShellHost::WinUI3Win32, ShellHost::Qt6}) {
        CHECK(pane_shortcut(host, Sidebar) == "Ctrl+Shift+B");
        CHECK(pane_shortcut(host, Inspector) == "Ctrl+Shift+I");
    }
    GuiOptionState options;
    options.set_string("check_apertures", "board.kicad_pcb");
    CHECK_FALSE(shell_options_valid(options));
    options.set_string("inspect_gerber", "plots");
    CHECK(shell_options_valid(options));
}

TEST_CASE("The shell selects the native window controls", "[native_shell]") {
    GuiDocument doc;
    GuiThemeTokens theme;
    const auto mac = shell_chrome(ShellHost::AppKitSwiftUI, doc, theme);
    CHECK(mac.traffic_lights);
    CHECK(mac.represented_file.empty());
    CHECK_FALSE(mac.edited_dot);
    CHECK_FALSE(mac.dwm_dark_title.has_value());
    const auto win = shell_chrome(ShellHost::WinUI3Win32, doc, theme);
    CHECK(win.dwm_dark_title == true);
    CHECK(win.per_monitor_dpi_v2);
    CHECK_FALSE(win.traffic_lights);
    theme.id = GuiThemeId::Light;
    CHECK(shell_chrome(ShellHost::WinUI3Win32, doc, theme).dwm_dark_title == false);
    const auto qt = shell_chrome(ShellHost::Qt6, doc, theme);
    CHECK(qt.compositor_decorations);
    CHECK(qt.active_desktop_style);
    CHECK_FALSE(qt.dwm_dark_title.has_value());
    CHECK_FALSE(qt.per_monitor_dpi_v2);
}

struct ShellFiles {
    std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("kr-shell-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ShellFiles() { REQUIRE(std::filesystem::create_directory(folder)); }
    ~ShellFiles() {
        std::error_code error;
        std::filesystem::remove_all(folder, error);
        CHECK_FALSE(error);
    }
};

TEST_CASE_METHOD(ShellFiles, "The title follows preview, edit, undo, redo and Save As", "[native_shell]") {
    const auto path = folder / "board #1.kicad_pcb";
    const auto copy = folder / "copy.kicad_pcb";
    std::ofstream(path) << "(kicad_pcb (version 20260206) (generator \"pcbnew\"))\n";
    GuiDocument doc;
    doc.open(path);
    const auto check = [&](const auto& file, bool dirty) {
        const auto mac = shell_chrome(ShellHost::AppKitSwiftUI, doc, {});
        CHECK(mac.represented_file == file);
        CHECK(mac.edited_dot == dirty);
        CHECK_FALSE(mac.modified_title);
        for (auto host : {ShellHost::WinUI3Win32, ShellHost::Qt6}) {
            const auto chrome = shell_chrome(host, doc, {});
            CHECK(chrome.modified_title == dirty);
            CHECK(chrome.represented_file.empty());
            CHECK_FALSE(chrome.edited_dot);
        }
    };
    GuiCommand change;
    change.base_revision = doc.revision();
    change.edits.upsert_properties.push_back({"Revision", "B"});
    doc.stage(change);
    check(path, false);
    doc.accept();
    check(path, true);
    doc.undo();
    check(path, false);
    doc.redo();
    check(path, true);
    doc.save_as(copy);
    check(copy, false);
}

TEST_CASE("The shell restores the window on a visible monitor", "[native_shell]") {
    NativeShell shell;
    REQUIRE(shell.place({{-900, -300, 1200, 800}, 150}, monitors));
    CHECK(shell.bounds().pixels == ShellRect{-1200, -200, 1200, 800});
    const auto record = shell.save();
    REQUIRE(shell.restore(record, monitors));
    CHECK(shell.save() == record);
    REQUIRE(shell.restore(record, std::array{primary}));
    CHECK(shell.bounds() == ShellBounds{{0, 0, 800, 533}, 100});
    REQUIRE(shell.restore(record, std::array{primary, ShellBounds{{-800, 0, 800, 600}, 150}}));
    CHECK(shell.bounds().pixels == ShellRect{-800, 0, 800, 600});
    REQUIRE(shell.place({{20000, 9000, 900, 400}}, std::array{ShellBounds{}, primary}));
    CHECK(shell.bounds().pixels == ShellRect{1020, 680, 900, 400});
    REQUIRE(shell.place({{0, 0, 1, 1}}, monitors));
    CHECK(shell.bounds().pixels == ShellRect{0, 0, 480, 320});
    REQUIRE(shell.place({{0, 0, 3840, 2160}}, std::array{ShellBounds{{0, 0, 3840, 2160}}}));
    CHECK(shell.bounds().pixels == ShellRect{0, 0, 3840, 2160});
}

TEST_CASE("DPI changes preserve logical window size and pane preferences", "[native_shell]") {
    NativeShell shell;
    shell.resize(Sidebar, 253);
    shell.resize(Inspector, 307);
    shell.toggle(Sidebar, 1024);
    const auto record = shell.save();
    for (int scale : {100, 125, 150, 175, 200, 250, 300}) {
        NativeShell other;
        const std::array areas{ShellBounds{{0, 0, 3840, 2160}, scale}};
        REQUIRE(other.restore(record, areas));
        CHECK(other.bounds() == ShellBounds{{0, 0, 1024 * scale / 100, 680 * scale / 100}, scale});
        const auto scaled = other.save();
        REQUIRE(other.restore(scaled, areas));
        CHECK(other.save() == scaled);
        CHECK(other.layout(1024).sidebar == 0);
        CHECK(other.layout(1024).inspector == 307);
        other.toggle(Sidebar, 1024);
        CHECK(other.layout(1024).sidebar == 253);
    }
}

TEST_CASE("Invalid preferences do not change the shell", "[native_shell]") {
    NativeShell shell;
    shell.resize(Inspector, 300);
    const auto good = shell.save();
    const auto replace = [&](const std::string& from, const std::string& to) {
        auto text = good;
        return text.replace(text.find(from), from.size(), to);
    };
    for (const auto& bad : {std::string(4097, ' '), std::string("{"), std::string("[]"),
                            good + "!", replace("\"x\":0", "\"x\":0,\"x\":1"),
                            replace("version\":1", "version\":2"), replace("1024", "0"),
                            replace("680", "-10"), replace("100", "301"), replace("100", "99"),
                            replace("220", "1.5"), replace("true", "1"), replace("false", "null"),
                            replace("1024", "2147483648"), replace("x\":0", "x\":2147483647"),
                            replace("sidebar_first", "unknown")}) {
        CHECK_FALSE(shell.restore(bad, monitors));
        CHECK(shell.save() == good);
    }
    CHECK_FALSE(shell.restore(good, {}));
    CHECK_FALSE(shell.restore(good, std::array{ShellBounds{}}));
    CHECK(shell.save() == good);
    REQUIRE(shell.restore(replace("x\":0", "x\":-2147483648"), monitors));
    CHECK(shell.bounds().pixels.x == 0);
    REQUIRE(shell.restore(replace("220", "-200"), monitors));
    CHECK(shell.layout(1024).sidebar == 180);
    REQUIRE(shell.restore(replace("300", "9999"), monitors));
    CHECK(shell.layout(3840).inspector == 480);
    CHECK(shell.layout(700).inspector == 219);
}

} // namespace
