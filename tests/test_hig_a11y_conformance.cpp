// SPDX-License-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/a11y_tree_nav.hpp"
#include "kr/audit_report.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/live_view.hpp"
#include "kr/native_dialogs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

namespace {
using namespace kr;
constexpr std::array hosts{ShellHost::AppKitSwiftUI, ShellHost::WinUI3Win32, ShellHost::Qt6};

double contrast(GuiColor ink, GuiColor paper) {
    // The surfaces in this matrix are opaque. Composite translucent ink before WCAG linearization.
    const auto blend = [a = ink.a](float f, float b) { return a * f + (1 - a) * b; };
    return gui_contrast_ratio({blend(ink.r, paper.r), blend(ink.g, paper.g), blend(ink.b, paper.b)}, paper);
}

bool meets_aa(double ratio, bool text) {
    return ratio >= (text ? 4.5 : 3.0);
}

TEST_CASE("HIG 5 - WCAG 2.2 AA and AAA text report", "[hig]") {
    for (const auto id : {GuiThemeId::Light, GuiThemeId::Dark}) {
        const auto t = gui_theme_tokens(id);
        for (bool high : {false, true}) {
            OsAppearance state;
            state.theme = id;
            state.high_contrast = high;
            const auto chrome = chrome_policy(state, 0);
            CAPTURE(t.name, high);
            int total = 0, aaa = 0;
            const auto pair = [&](const char* role, GuiColor fg, GuiColor bg, bool text = true) {
                const double ratio = contrast(fg, bg);
                INFO("src/gui_theme.cpp / src/os_accessibility.cpp - " << role);
                CAPTURE(ratio);
                CHECK(bg.a == 1);
                CHECK(meets_aa(ratio, text));
                if (text) {
                    ++total;
                    if (ratio >= 7) ++aaa;
                    else std::cout << t.name << " " << role << " below AAA: " << ratio << '\n';
                }
            };
            pair("body", chrome.text, chrome.background);
            pair("selected text", chrome.selected_text, chrome.selection);
            pair("selection", chrome.selection, chrome.background, false);
            pair("focus", chrome.focus, chrome.background, false);
            if (!high) {
                for (const auto bg : {t.canvas_bg, t.sidebar_bg, t.header_bg, t.card_bg, t.input_bg}) {
                    CAPTURE(bg.hex());
                    pair("primary", t.text_primary, bg);
                    pair("secondary", t.text_secondary, bg);
                    pair("muted", t.text_muted, bg);
                    pair("focus ring", t.focus_ring, bg, false);
                }
                for (const auto bg : {t.accent_primary, t.accent_primary_hover, t.accent_primary_active})
                    pair("button", t.text_on_accent, bg);
                pair("code", t.text_code, t.code_bg);
                pair("pass", t.status_ok_fg, t.status_ok_bg);
                pair("warning", t.status_warn_fg, t.status_warn_bg);
                pair("error", t.status_error_fg, t.status_error_bg);
                pair("info", t.status_info_fg, t.status_info_bg);
            }
            std::cout << t.name << (high ? " high contrast" : "") << " AAA (7:1): "
                      << aaa << '/' << total << " text pairs\n";
        }
    }
    CHECK_FALSE(meets_aa(contrast({0, 0, 0, 0.1f}, {1, 1, 1}), false));
    CHECK_FALSE(meets_aa(4.49, true));
    CHECK(meets_aa(4.5, true));
    CHECK(meets_aa(3, false));
}

bool safe_default(const DialogLayout& layout) {
    const auto key = layout.key(DialogKey::Return);
    return key == layout.default_button && (!key || button_role(*key) == DialogRole::Accept);
}

bool primary_order(const DialogLayout& layout) {
    using enum DialogButton;
    if (layout.host == DialogHost::Kde)
        return layout.use_qt_roles() && std::ranges::is_permutation(layout.buttons, std::array{Open, Cancel});
    return layout.buttons == (layout.host == DialogHost::Windows ? std::vector{Open, Cancel}
                                                                : std::vector{Cancel, Open});
}

TEST_CASE("src/native_dialogs.cpp - HIG 7 and 10 - button order and safe keys", "[hig]") {
    using enum DialogButton;
    for (auto host : {DialogHost::Mac, DialogHost::Windows, DialogHost::Gnome, DialogHost::Kde}) {
        CAPTURE(host);
        auto open = dialog_layout(host, Open);
        CHECK(primary_order(open));
        CHECK(open.key(DialogKey::Return) == Open);
        const auto close = dialog_layout(host, Save, Cancel, DontSave);
        CHECK(close.separate == DontSave);
        if (host == DialogHost::Windows) CHECK(close.buttons == std::vector{Save, DontSave, Cancel});
        else if (host == DialogHost::Kde) CHECK(close.use_qt_roles());
        else {
            // The destructive action is separate. Cancel leads the primary pair.
            auto pair = close.buttons;
            CHECK(std::erase(pair, DontSave) == 1);
            CHECK(pair == std::vector{Cancel, Save});
        }
        for (auto layout : {open, close, dialog_layout(host, Reset),
                            dialog_layout(host, Reload), dialog_layout(host, Discard)}) {
            CHECK(safe_default(layout));
            CHECK(layout.key(DialogKey::Escape) == Cancel);
            CHECK(layout.key(DialogKey::CommandPeriod) ==
                  (host == DialogHost::Mac ? std::optional{Cancel} : std::nullopt));
            if (layout.separate) {
                CHECK_FALSE(layout.key(DialogKey::Return));
                CHECK(layout.initial_focus() == Cancel);
            }
        }
        for (auto kind : {PickerKind::Open, PickerKind::Save, PickerKind::Folder, PickerKind::Color, PickerKind::Print}) {
            const auto picker = native_picker(host, {kind, "Picker", {}, {}, {}});
            for (auto source : {"osascript", "zenity", "kdialog"})
                CHECK(std::holds_alternative<PickerError>(picker.receive(source, PickerCancelled{})));
        }
    }
    auto bad = dialog_layout(DialogHost::Mac, Open);
    std::reverse(bad.buttons.begin(), bad.buttons.end());
    CHECK_FALSE(primary_order(bad));
    bad.default_button = Discard;
    CHECK_FALSE(safe_default(bad));
}

bool allowed(const MenuKey& k, ShellHost host, std::string_view id) {
    const bool mac = host == ShellHost::AppKitSwiftUI;
    if (mac && k.control && !k.command)
        return k.key == "F6" && !k.option && id == (k.shift ? "previous-pane" : "next-pane");
    if (k.command && (!mac || k.key == "Tab" || k.key == "Space" || k.key == "H")) return false;
    return !(k.option && (k.key == "Tab" || k.key == "F4"));
}

// Deterministic font metrics, independent of the fonts installed on a CI machine.
TextExtent measure(std::string_view label, int px, bool) {
    return {static_cast<int>(label.size()) * px / 2, px + px / 4};
}

bool fits(const TextLayout& layout, TextExtent viewport, const std::vector<std::string>& labels) {
    if (layout.controls.size() != labels.size()) return false;
    int bottom = 0;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const auto size = measure(labels[i], layout.font_px, true);
        const auto box = layout.controls[i];
        if (box.width < size.width || box.height < size.height || box.x < 0 || box.y < bottom ||
            box.x + box.width > layout.content_width) return false;
        bottom = box.y + box.height;
    }
    return bottom <= layout.content_height && (layout.content_width <= viewport.width || layout.scroll_x) &&
           (layout.content_height <= viewport.height || layout.scroll_y);
}

TEST_CASE("HIG 4 and 6 - native shortcuts and labels at 1024 x 680", "[hig]") {
    for (auto host : hosts) {
        CAPTURE(host);
        constexpr TextExtent window{1024, 680};
        const auto split = NativeShell{}.layout(window.width);
        CHECK(split.inspector_start() + split.inspector == window.width);
        CHECK(split.canvas >= NativeShell::min_canvas);
        const auto bar = native_menus(host, {}, window.width, GuiDocument{});
        std::vector<std::string> labels;
        std::set<std::string> used;
        for (const auto& menu : bar.menus) {
            for (const auto& item : menu.items) {
                labels.push_back(item.label);
                for (const auto& key : item.keys) {
                    const auto text = shortcut_text(host, key, false);
                    INFO("src/native_menus.cpp - " << item.id << " " << text);
                    CHECK(used.insert(text).second);
                    if (item.system_key) {
                        CHECK(host == ShellHost::WinUI3Win32);
                        CHECK(item.id == "quit");
                        CHECK(text == "Alt+F4");
                        CHECK_FALSE(bar.command(key));
                    } else {
                        CHECK(allowed(key, host, item.id));
                        if (item.enabled) CHECK(bar.command(key) == item.id);
                    }
                }
            }
        }
        for (auto percent : {100u, 200u}) {
            INFO("src/os_accessibility.cpp - clipped or overlapping labels at " << percent << "%");
            OsAppearance state;
            state.text_percent = percent;
            auto layout = layout_controls(state, 14, window, labels, measure);
            REQUIRE(layout);
            CHECK(layout->font_px == (percent == 200 ? 28 : 14));
            REQUIRE(fits(*layout, window, labels));
            REQUIRE_FALSE(layout->controls.empty());
            layout->controls.front().width = 1;
            CHECK_FALSE(fits(*layout, window, labels));
        }
    }
    CHECK_FALSE(allowed({"O", true}, ShellHost::AppKitSwiftUI, "open"));
    CHECK_FALSE(allowed({"Tab", false, true}, ShellHost::Qt6, "open"));
}

TEST_CASE("src/a11y_tree_nav.cpp - HIG 9 - keyboard traversal has an exit at every stop", "[hig]") {
    using enum A11yRole;
    using Kind = A11yResult::Kind;
    constexpr ShellRect box{4, 4, 44, 32};
    for (auto host : hosts) {
        GuiDocument document;
        const auto menus = [&] { return native_menus(host, {}, 1024, document); };
        REQUIRE(menus().command(primary_key(host, "O")) == "open");
        document.open(std::filesystem::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "native-front.kicad_pcb");
        const auto bar = menus();
        CHECK(bar.command(primary_key(host, "F")) == "find");
        GuiCommand edit;
        edit.base_revision = document.revision();
        edit.edits.upsert_properties.push_back({"Revision", "B"});
        document.stage(edit);
        CHECK(menus().command({"Esc"}) == "cancel");
        CHECK_FALSE(menus().command(primary_key(host, "S")));
        document.accept();
        CHECK(menus().command(primary_key(host, "S")) == "save");
        if (host != ShellHost::WinUI3Win32) CHECK(menus().command(primary_key(host, "Q")) == "quit");
        std::vector<A11yNode> nodes;
        std::vector<std::string> panes;
        for (const auto& menu : bar.menus) {
            nodes.push_back({menu.title, "", menu.title, List, box});
            bool first = true;
            for (const auto& item : menu.items) {
                if (item.enabled && first) {
                    panes.push_back(item.id);
                    first = false;
                }
                nodes.push_back({item.id, menu.title, item.label, ListRow, box, "", item.id, item.enabled});
            }
        }
        for (auto view : {Pcb, Schematic, View3d}) {
            const auto id = "canvas" + std::to_string(panes.size());
            panes.push_back(id);
            nodes.push_back({id, "", "Design", view, box});
            nodes.push_back({id + ".pad", id, "U1 pad 1", Pad, box});
        }
        A11yTreeNav nav(host);
        REQUIRE(nav.sync(nodes));
        const bool mac = host == ShellHost::AppKitSwiftUI;
        for (bool back : {false, true}) {
            if (back) std::reverse(panes.begin(), panes.end());
            for (const auto& id : panes) {
                CAPTURE(host, id, back);
                REQUIRE(nav.key({"Tab", false, false, back}).target == id);
                if (id.starts_with("canvas")) {
                    CHECK(nav.key({"ArrowUp"}).action == A11yAction::Pan);
                    CHECK(nav.key({"+"}).action == A11yAction::ZoomIn);
                    CHECK(nav.key({"F"}).action == A11yAction::Fit);
                    REQUIRE(nav.key({"Enter"}).target == id + ".pad");
                    CHECK(nav.key({"Space"}).action == A11yAction::Select);
                    CHECK(nav.key({"Enter"}).action == A11yAction::Inspect);
                    CHECK(nav.key({"Escape"}).kind == Kind::Escape);
                    REQUIRE(nav.perform(id + ".pad", A11yAction::Focus).kind == Kind::Focused);
                } else {
                    const auto first = std::ranges::find(nodes, id, &A11yNode::id);
                    REQUIRE(first != nodes.end());
                    for (const auto& row : nodes) {
                        if (row.parent != first->parent || !row.enabled) continue;
                        REQUIRE(nav.key({"Enter"}).command == row.id);
                        CHECK(nav.key({"Escape"}).kind == Kind::Escape);
                        CHECK(nav.focus().empty());
                        REQUIRE(nav.perform(row.id, A11yAction::Focus).kind == Kind::Focused);
                        nav.key({"ArrowDown"});
                    }
                }
            }
            CHECK(nav.key({"Tab", false, false, back}).kind == (back ? Kind::LeaveBackward : Kind::LeaveForward));
            for (const auto& id : panes) CHECK(nav.key({"F6", mac, false, back}).target == id);
            CHECK(nav.key({"F6", mac, false, back}).target == panes.front());
            nav.blur();
        }
    }
}

// Python runs this case in an empty temporary directory. No server, toolkit or display is needed.
TEST_CASE("Export generated pages for the HIG parser", "[.hig-export]") {
    REQUIRE(std::getenv("KR_HIG_EXPORT") != nullptr);
    const auto gerber = inspect_gerber_html(".", {});
    CHECK((std::ofstream("gerber.html") << gerber.html).good());
    CHECK((std::ofstream("live.html") << LiveViewServer::index_html()).good());
    CHECK((std::ofstream("scene.html") << LiveViewServer::index_html("", true)).good());
    CHECK((std::ofstream("audit.html") << render_unified_audit_html({})).good());
}
} // namespace
